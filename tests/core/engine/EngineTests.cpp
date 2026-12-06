// nowave::Engine (phase-1 P09): synchronous simulate() and the simulation thread, callbacks,
// debounce, sample-rate change without a new trace, allocation-free process(), kernel handover
// under stress, the memory budget with 8 x 8 paths, callbacks that stop or destroy the engine,
// and on the GPU the device switch, the CPU fallback after a device loss mid-trace and the time
// slices of the dispatches (review R1-W3). Also exceptions in a pass, injected through the fault
// hook of the engine (reviews R1-W1, R2-W1), a sample-rate change while the thread runs (R2-W2)
// and NaN/Inf in the input (R2). Phase 3 (P3-02): the 8 source slots (inactive slots cost no
// trace and stay silent, [sources]), the idle load of the simulation thread and a restart without
// a new trace ([idle]). Phase 3 (P3-05): the IR serials of the IR callback and the audio thread
// ([serial]) and the memory budget with the occupied paths only.

#include "SimTestScenes.h"

#include "engine/FaultInjection.h"

#include <nowave/convolution/Convolver.h>
#include <nowave/engine/Engine.h>
#include <nowave/nowave.hpp>
#include <nowave/scene/RoomPresets.h>

#include "support/AllocationCounter.h"

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace nowave;
using namespace nowave::test;

namespace
{
using Clock = std::chrono::steady_clock;

bool waitFor(const std::function<bool()>& done, double seconds)
{
    const auto end = Clock::now() + std::chrono::duration<double>(seconds);
    while (!done())
    {
        if (Clock::now() > end)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

/**
 * Waits until the simulation thread has found no work due after the latest input change (test
 * hook, P3-17): every change made before the call is taken and its pass is over or skipped, also
 * if that happened before the call. Timings cannot tell this: between two passes the status is
 * Ready while the next pass is already due. For tests with one engine (the hook is process-wide).
 */
bool waitUntilThreadIdle(double seconds)
{
    return waitFor([] { return engine::testing::simulationIdle(); }, seconds);
}

std::shared_ptr<const RoomMesh> studio()
{
    static const std::shared_ptr<const RoomMesh> mesh = RoomPresets::createMesh(RoomPresetId::Studio);
    return mesh;
}

/** Collects log lines (any thread). */
struct LogSink
{
    std::mutex mutex;
    std::vector<std::string> lines;

    LogCallback callback()
    {
        return [this](LogLevel, std::string_view message)
        {
            const std::lock_guard<std::mutex> lock(mutex);
            lines.emplace_back(message);
        };
    }
    bool contains(const std::string& text)
    {
        const std::lock_guard<std::mutex> lock(mutex);
        return std::any_of(lines.begin(), lines.end(),
                           [&](const std::string& line) { return line.find(text) != std::string::npos; });
    }
};

EngineConfig cpuConfig(int sources, int receivers, LogSink* log = nullptr)
{
    EngineConfig config;
    config.sampleRate = 48000.0;
    config.maxBlockSize = 512;
    config.numSources = sources;
    config.numReceivers = receivers;
    config.device = DeviceId::cpu();
    config.cpuThreads = kTestCpuThreads;
    if (log != nullptr)
        config.log = log->callback();
    return config;
}

SimulationSettings quickSettings()
{
    SimulationSettings settings;
    settings.rays = 512;
    settings.bounces = 8;
    return settings;
}

/** The plugin's default 1 x 1 scene (vocal -> cardioid microphone) in the studio preset. */
void setDefaultScene(Engine& engine)
{
    engine.setScene(studio());
    const EmitterLayout layout = makeEmitterLayout(EmitterTypeSetup {});
    REQUIRE(engine.setEmitters(layout.sources, layout.receivers));
    engine.setSettings(quickSettings());
}

/** SpeakerBox -> Ears (2 x 2) with the source moved by dx metres. */
void setStereoEmitters(Engine& engine, float dx = 0.0f)
{
    EmitterTypeSetup types;
    types.outputType = OutputType::SpeakerBox;
    types.inputType = InputType::Ears;
    types.source.position.x += dx;
    const EmitterLayout layout = makeEmitterLayout(types);
    REQUIRE(engine.setEmitters(layout.sources, layout.receivers));
}

double pathEnergy(const ImpulseResponseSet& irs, int receiver, int source)
{
    double sum = 0.0;
    const float* h = irs.path(receiver, source);
    for (int n = 0; n < irs.length; ++n)
        sum += static_cast<double>(h[n]) * h[n];
    return sum;
}

/** Audio buffers for numSources inputs and numReceivers outputs. */
struct AudioBuffers
{
    AudioBuffers(int sources, int receivers, int length)
        : input(static_cast<std::size_t>(sources), std::vector<float>(static_cast<std::size_t>(length))),
          output(static_cast<std::size_t>(receivers), std::vector<float>(static_cast<std::size_t>(length)))
    {
        for (auto& channel : input)
            in.push_back(channel.data());
        for (auto& channel : output)
            out.push_back(channel.data());
    }
    void fillNoise(std::uint32_t seed)
    {
        std::mt19937 random(seed);
        std::uniform_real_distribution<float> uniform(-1.0f, 1.0f);
        for (auto& channel : input)
            for (float& v : channel)
                v = uniform(random);
    }
    bool outputFinite() const
    {
        for (const auto& channel : output)
            for (const float v : channel)
                if (!std::isfinite(v))
                    return false;
        return true;
    }
    double outputEnergy() const
    {
        double sum = 0.0;
        for (const auto& channel : output)
            for (const float v : channel)
                sum += static_cast<double>(v) * v;
        return sum;
    }

    std::vector<std::vector<float>> input;
    std::vector<std::vector<float>> output;
    std::vector<const float*> in;
    std::vector<float*> out;
};

std::optional<DeviceInfo> firstGpu()
{
    for (const auto& device : Engine::listDevices())
        if (device.kind != DeviceKind::Cpu)
            return device;
    return std::nullopt;
}
} // namespace

// ------------------------------------------------------------------------------- simulate()
TEST_CASE("simulate() on the CPU in a room: Ready, one status and one IR callback", "[engine]")
{
    Engine engine(cpuConfig(2, 2));
    CHECK(engine.status().status == SimulationStatus::Idle);
    CHECK(engine.impulseResponses() == nullptr);
    CHECK(engine.tailSeconds() == 0.0);
    setDefaultScene(engine);

    std::atomic<int> statusCalls { 0 };
    std::atomic<int> irCalls { 0 };
    SimulationStatus reported = SimulationStatus::Idle;
    std::shared_ptr<const ImpulseResponseSet> delivered;
    const auto caller = std::this_thread::get_id();
    bool onCallerThread = true;
    engine.setCallbacks(
        [&](const EngineStatus& status)
        {
            ++statusCalls;
            reported = status.status;
            onCallerThread = onCallerThread && std::this_thread::get_id() == caller;
        },
        [&](std::shared_ptr<const ImpulseResponseSet> irs)
        {
            ++irCalls;
            delivered = std::move(irs);
            onCallerThread = onCallerThread && std::this_thread::get_id() == caller;
        });

    const SimulationResult result = engine.simulate();
    INFO(result.error);
    REQUIRE(result.status == SimulationStatus::Ready);
    CHECK(statusCalls == 1);
    CHECK(irCalls == 1);
    CHECK(reported == SimulationStatus::Ready);
    CHECK(onCallerThread);

    REQUIRE(result.impulseResponses != nullptr);
    CHECK(result.impulseResponses == delivered);
    CHECK(result.impulseResponses == engine.impulseResponses());
    const ImpulseResponseSet& irs = *result.impulseResponses;
    CHECK(irs.numSources == 2); // padded to the configured channels
    CHECK(irs.numReceivers == 2);
    CHECK(irs.sampleRate == 48000.0);
    CHECK(irs.length >= 4800); // at least 0.1 s (E2)
    CHECK(std::abs(pathEnergy(irs, 0, 0) - 1.0) < 1e-3); // E1: receiver 0 has one source
    CHECK(pathEnergy(irs, 0, 1) == 0.0);
    CHECK(pathEnergy(irs, 1, 0) == 0.0);
    CHECK(pathEnergy(irs, 1, 1) == 0.0);
    CHECK(engine.tailSeconds() == irs.durationSeconds());

    const EngineStatus status = engine.status();
    CHECK(status.status == SimulationStatus::Ready);
    CHECK(status.traces == 1);
    CHECK(status.syntheses == 1);
    REQUIRE(status.activeDevice.has_value());
    CHECK(status.activeDevice->kind == DeviceKind::Cpu);
    CHECK_FALSE(status.fallbackActive);
    CHECK_FALSE(status.irTruncated);
    CHECK(status.liveKernelSets == 1); // pending, not yet taken by process()

    // The same scene gives the same IR (fixed seed).
    const SimulationResult again = engine.simulate();
    REQUIRE(again.status == SimulationStatus::Ready);
    CHECK(again.impulseResponses->data == irs.data);
    CHECK(engine.status().traces == 2);
}

TEST_CASE("simulate() reports missing input and refuses to run beside the thread", "[engine]")
{
    LogSink log;
    Engine engine(cpuConfig(2, 2, &log));
    std::atomic<int> statusCalls { 0 };
    engine.setCallbacks([&](const EngineStatus&) { ++statusCalls; }, {});

    SimulationResult result = engine.simulate();
    CHECK(result.status == SimulationStatus::NoRoom);
    CHECK_FALSE(result.error.empty());
    CHECK(result.impulseResponses == nullptr);
    CHECK(statusCalls == 1);

    engine.setScene(studio());
    result = engine.simulate();
    CHECK(result.status == SimulationStatus::Failed); // no emitters yet
    CHECK(result.error.find("setEmitters") != std::string::npos);

    // Invalid emitters are rejected and leave the previous ones.
    const EmitterLayout layout = makeEmitterLayout(EmitterTypeSetup {});
    const std::vector<Emitter> three(3, layout.sources[0]);
    CHECK_FALSE(engine.setEmitters(three, layout.receivers));
    CHECK_FALSE(engine.setEmitters({}, layout.receivers));
    Emitter broken = layout.sources[0];
    broken.position.x = std::nanf("");
    CHECK_FALSE(engine.setEmitters(std::vector<Emitter> { broken }, layout.receivers));
    broken = layout.sources[0];
    broken.pattern = static_cast<MicrophonePattern>(7);
    CHECK_FALSE(engine.setEmitters(std::vector<Emitter> { broken }, layout.receivers));
    REQUIRE(engine.setEmitters(layout.sources, layout.receivers));
    engine.setSettings(quickSettings());

    REQUIRE(engine.start());
    result = engine.simulate();
    CHECK(result.status == SimulationStatus::Failed);
    CHECK(result.error.find("thread") != std::string::npos);
    CHECK(engine.stop());
    CHECK(engine.simulate().status == SimulationStatus::Ready);

    // Out-of-range configurations are rejected by the constructor.
    EngineConfig invalid = cpuConfig(2, 2);
    invalid.numSources = 9;
    CHECK_THROWS_AS(Engine(invalid), std::invalid_argument);
    invalid = cpuConfig(2, 2);
    invalid.sampleRate = 8000.0;
    CHECK_THROWS_AS(Engine(invalid), std::invalid_argument);
    for (const double seconds : { 0.0, -0.1, 1.5, std::nan("") }) // P5-06d: (0, 1] s
    {
        invalid = cpuConfig(2, 2);
        invalid.crossfadeSeconds = seconds;
        CHECK_THROWS_AS(Engine(invalid), std::invalid_argument);
    }
    CHECK_FALSE(engine.prepare(20000.0, 512));
    CHECK_FALSE(engine.prepare(48000.0, 0));
}

// ------------------------------------------------------------------------------ thread, debounce
TEST_CASE("Debounce: 10 rapid changes give at most 3 simulations", "[engine]")
{
    Engine engine(cpuConfig(2, 2));
    engine.setScene(studio());
    // Fast passes (a few ms): without the debounce every change would get its own pass.
    SimulationSettings settings;
    settings.rays = kMinRayCount;
    settings.bounces = 2;
    engine.setSettings(settings);
    setStereoEmitters(engine);
    std::atomic<int> statusCalls { 0 };
    std::atomic<bool> onSimulationThread { true };
    const auto caller = std::this_thread::get_id();
    engine.setCallbacks(
        [&](const EngineStatus&)
        {
            ++statusCalls;
            if (std::this_thread::get_id() == caller)
                onSimulationThread = false;
        },
        {});

    REQUIRE(engine.start());
    REQUIRE(waitFor([&] { return engine.status().status == SimulationStatus::Ready; }, 30.0));
    CHECK(onSimulationThread);
    const std::uint64_t first = engine.status().traces;
    CHECK(first == 1);

    for (int i = 1; i <= 10; ++i)
    {
        setStereoEmitters(engine, 0.05f * static_cast<float>(i));
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    // Wait until the thread has taken every change and its passes are over (P3-17: "traces
    // unchanged for 400 ms and Ready" also held in the 40 ms debounce before a pass already due).
    REQUIRE(waitUntilThreadIdle(30.0));
    CHECK(engine.status().status == SimulationStatus::Ready);
    const std::uint64_t afterBurst = engine.status().traces - first;
    INFO("simulations after 10 changes: " << afterBurst);
    CHECK(afterBurst >= 1);
    CHECK(afterBurst <= 3);

    // Below the thresholds (2 mm, 0.5 degree) nothing is traced again.
    {
        EmitterTypeSetup types;
        types.outputType = OutputType::SpeakerBox;
        types.inputType = InputType::Ears;
        types.source.position.x += 0.5f + 0.002f;
        types.source.yawDegrees += 0.5f;
        const EmitterLayout layout = makeEmitterLayout(types);
        REQUIRE(engine.setEmitters(layout.sources, layout.receivers));
    }
    REQUIRE(waitUntilThreadIdle(30.0)); // the thread has taken the change
    CHECK(engine.status().traces - first == afterBurst);
    CHECK(engine.stop());
}

// --------------------------------------------------------------------------------- sample rate
TEST_CASE("Sample rate 48 -> 96 kHz: new synthesis without a new trace, same tail", "[engine]")
{
    Engine engine(cpuConfig(2, 2));
    engine.setScene(studio());
    engine.setSettings(quickSettings());
    setStereoEmitters(engine);
    std::atomic<int> irCalls { 0 };
    engine.setCallbacks({}, [&](std::shared_ptr<const ImpulseResponseSet>) { ++irCalls; });

    REQUIRE(engine.simulate().status == SimulationStatus::Ready);
    const double tail48 = engine.tailSeconds();
    const int length48 = engine.impulseResponses()->length;
    CHECK(engine.status().traces == 1);

    // Only the block size: nothing is synthesised.
    REQUIRE(engine.prepare(48000.0, 256));
    CHECK(engine.status().syntheses == 1);
    CHECK(engine.impulseResponses() != nullptr);

    REQUIRE(engine.prepare(96000.0, 512));
    EngineStatus status = engine.status();
    CHECK(status.traces == 1);
    CHECK(status.syntheses == 2);
    CHECK(status.status == SimulationStatus::Ready);
    CHECK(irCalls == 2);
    const auto irs96 = engine.impulseResponses();
    REQUIRE(irs96 != nullptr);
    CHECK(irs96->sampleRate == 96000.0);
    INFO("tail at 48 kHz " << tail48 << " s (" << length48 << " samples), at 96 kHz "
                           << engine.tailSeconds() << " s (" << irs96->length << " samples)");
    CHECK(std::abs(engine.tailSeconds() - tail48) <= 1.0 / 48000.0);
    CHECK(std::abs(pathEnergy(*irs96, 0, 0) + pathEnergy(*irs96, 0, 1) - 1.0) < 1e-3);

    // With the thread running the resynthesis happens there, again without a trace.
    REQUIRE(engine.start());
    REQUIRE(engine.prepare(44100.0, 512));
    REQUIRE(waitFor([&] { return engine.status().syntheses == 3; }, 30.0));
    REQUIRE(waitFor([&] { return engine.impulseResponses() != nullptr; }, 10.0));
    CHECK(engine.impulseResponses()->sampleRate == 44100.0);
    CHECK(engine.status().traces == 1);
    CHECK(std::abs(engine.tailSeconds() - tail48) <= 1.0 / 44100.0);
    CHECK(engine.stop());
}

// ---------------------------------------------------------------------------- audio thread
TEST_CASE("process() is silent without an IR and allocation-free, also for blocks > maxBlockSize",
          "[engine]")
{
    Engine engine(cpuConfig(2, 2));
    AudioBuffers buffers(2, 2, 8192);
    buffers.fillNoise(1);
    for (auto& channel : buffers.output)
        std::fill(channel.begin(), channel.end(), 1.0f);
    engine.process(buffers.in.data(), buffers.out.data(), 3000);
    CHECK(buffers.outputEnergy() == 0.0 + 2.0 * (8192 - 3000)); // only the 3000 samples were cleared

    engine.setScene(studio());
    engine.setSettings(quickSettings());
    setStereoEmitters(engine);
    REQUIRE(engine.simulate().status == SimulationStatus::Ready);

    const int blocks[] = { 1, 64, 511, 512, 513, 3000, 8192, 100, 2048 };
    std::size_t allocations = 0;
    std::size_t deallocations = 0;
    double energy = 0.0;
    bool finite = true;
    {
        ScopedAllocationCounter counter;
        // Pick-up, warm-up and fade-in of the first set, then steady state.
        for (int round = 0; round < 20; ++round)
            for (const int block : blocks)
            {
                engine.process(buffers.in.data(), buffers.out.data(), block);
                finite = finite && std::isfinite(buffers.output[0][0]);
            }
        allocations = counter.allocations();
        deallocations = counter.deallocations();
    }
    CHECK(allocations == 0);
    CHECK(deallocations == 0);
    CHECK(finite);

    // A second IR crossfades in; still nothing allocated or freed on the audio thread.
    setStereoEmitters(engine, 0.3f);
    REQUIRE(engine.simulate().status == SimulationStatus::Ready);
    {
        ScopedAllocationCounter counter;
        for (int round = 0; round < 20; ++round)
            for (const int block : blocks)
                engine.process(buffers.in.data(), buffers.out.data(), block);
        engine.reset();
        engine.process(buffers.in.data(), buffers.out.data(), 4096);
        allocations = counter.allocations();
        deallocations = counter.deallocations();
    }
    CHECK(allocations == 0);
    CHECK(deallocations == 0);
    energy = buffers.outputEnergy();
    CHECK(energy > 0.0);
    CHECK(buffers.outputFinite());
}

TEST_CASE("Meta-test: the allocation counter sees an allocation beside process()", "[engine]")
{
    // Counter-check of the test above: the same window detects a deliberate allocation.
    Engine engine(cpuConfig(1, 1));
    AudioBuffers buffers(1, 1, 512);
    std::size_t allocations = 0;
    {
        ScopedAllocationCounter counter;
        engine.process(buffers.in.data(), buffers.out.data(), 512);
        // Through a volatile pointer: clang (AppleClang) may elide a new/delete pair whose pointer
        // does not escape, and then the window would see nothing although the counter works.
        std::vector<float>* volatile leak = new std::vector<float>(16);
        delete leak;
        allocations = counter.allocations();
    }
    CHECK(allocations >= 1);
}

TEST_CASE("Kernel handover under stress: moving emitters while the audio thread runs", "[engine]")
{
    Engine engine(cpuConfig(2, 2));
    engine.setScene(studio());
    SimulationSettings settings;
    settings.rays = 256;
    settings.bounces = 6;
    engine.setSettings(settings);
    setStereoEmitters(engine);
    std::atomic<int> irCalls { 0 };
    engine.setCallbacks({}, [&](std::shared_ptr<const ImpulseResponseSet>) { ++irCalls; });
    REQUIRE(engine.start());

    std::atomic<bool> audioRuns { true };
    std::atomic<bool> audioPaused { false };
    std::atomic<bool> finite { true };
    std::atomic<int> maxLive { 0 };
    std::atomic<std::int64_t> processed { 0 };
    std::thread audioThread(
        [&]
        {
            AudioBuffers buffers(2, 2, 1024);
            buffers.fillNoise(7);
            std::mt19937 random(11);
            std::uniform_int_distribution<int> blockSize(1, 1024);
            while (audioRuns.load())
            {
                if (audioPaused.load())
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    continue;
                }
                const int n = blockSize(random);
                engine.process(buffers.in.data(), buffers.out.data(), n);
                processed += n;
                if (!std::isfinite(buffers.output[0][0]) || !std::isfinite(buffers.output[1][n - 1]))
                    finite = false;
            }
        });

    const auto watchLive = [&]
    {
        const int live = engine.status().liveKernelSets;
        int seen = maxLive.load();
        while (live > seen && !maxLive.compare_exchange_weak(seen, live))
        {
        }
    };
    // Phase 1: fast changes while the audio runs. Phase 2: the audio stalls (no set retires),
    // the changes go on: the flow control must keep the number of kernel sets bounded. Each phase
    // lasts at least 1.5 s and until two IRs were handed over in it, at most 30 s (P3-17: waits
    // for the IRs instead of counting them in a fixed time; an unoptimised build needs about a
    // second per pass).
    constexpr int kIrsPerPhase = 2;
    std::array<int, 2> phaseIrs {};
    for (int phase = 0; phase < 2; ++phase)
    {
        audioPaused = phase == 1;
        const int irsBefore = irCalls.load();
        const auto start = Clock::now();
        const auto busy = [&]
        {
            const auto elapsed = Clock::now() - start;
            return elapsed < std::chrono::seconds(30)
                   && (elapsed < std::chrono::milliseconds(1500) || irCalls.load() - irsBefore < kIrsPerPhase);
        };
        for (int i = 0; busy(); ++i)
        {
            setStereoEmitters(engine, 0.02f * static_cast<float>(i % 40));
            for (int k = 0; k < 6; ++k)
            {
                watchLive();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
        phaseIrs[static_cast<std::size_t>(phase)] = irCalls.load() - irsBefore;
    }
    audioPaused = false;
    std::this_thread::sleep_for(std::chrono::milliseconds(300)); // the audio thread catches up
    watchLive();
    CHECK(engine.stop());
    audioRuns = false;
    audioThread.join();

    INFO("IRs " << irCalls.load() << " (audio runs " << phaseIrs[0] << ", audio stalls " << phaseIrs[1]
                << "), traces " << engine.status().traces << ", most kernel sets alive " << maxLive.load()
                << ", samples processed " << processed.load());
    CHECK(phaseIrs[0] >= kIrsPerPhase);
    CHECK(phaseIrs[1] >= kIrsPerPhase);
    CHECK(irCalls.load() >= 4);
    CHECK(finite);
    CHECK(maxLive.load() <= Engine::kMaxLiveKernelSets);
    CHECK(maxLive.load() >= 1);
    // After the stop at most the playing set, an incoming one and a pending one remain.
    CHECK(engine.status().liveKernelSets <= 3);
}

TEST_CASE("8 x 8 smoke test: the IR length respects the memory budget", "[engine]")
{
    EngineConfig config = cpuConfig(8, 8);
    config.memoryBudgetBytes = std::size_t(16) << 20; // 16 MiB for 64 paths
    Engine engine(config);
    engine.setScene(studio());
    SimulationSettings settings;
    settings.rays = 256;
    settings.bounces = kMaxRayBounces; // a tail longer than the budget allows (about 0.12 s)
    engine.setSettings(settings);
    std::vector<Emitter> sources;
    std::vector<Emitter> receivers;
    for (int i = 0; i < 8; ++i)
    {
        sources.push_back(emitter({ -2.0f + 0.1f * i, 1.2f + 0.1f * i, -1.5f + 0.4f * i }, { 1, 0, 0 },
                                  MicrophonePattern::Cardioid));
        receivers.push_back(emitter({ 2.0f - 0.1f * i, 1.5f, -1.5f + 0.4f * i }, { -1, 0, 0 },
                                    MicrophonePattern::Omnidirectional));
    }
    REQUIRE(engine.setEmitters(sources, receivers));

    const SimulationResult result = engine.simulate();
    INFO(result.error);
    REQUIRE(result.status == SimulationStatus::Ready);
    const ImpulseResponseSet& irs = *result.impulseResponses;
    CHECK(irs.numSources == 8);
    CHECK(irs.numReceivers == 8);
    CHECK(result.irTruncated);
    CHECK(engine.status().irTruncated);
    const std::size_t paths = 64;
    const std::size_t budgetUse = Engine::kIrCopies * paths * static_cast<std::size_t>(irs.length) * sizeof(float)
                                  + Engine::kMaxLiveKernelSets * Convolver::kernelSetBytes(64, irs.length);
    INFO("IR length " << irs.length << " samples, budget use " << budgetUse << " of "
                      << config.memoryBudgetBytes << " bytes");
    CHECK(budgetUse <= config.memoryBudgetBytes);
    // The budget is used: one partition more would not fit.
    CHECK(Engine::kIrCopies * paths * static_cast<std::size_t>(irs.length + 64) * sizeof(float)
              + Engine::kMaxLiveKernelSets * Convolver::kernelSetBytes(64, irs.length + 64)
          > config.memoryBudgetBytes);
    for (int r = 0; r < 8; ++r)
    {
        double energy = 0.0;
        for (int s = 0; s < 8; ++s)
            energy += pathEnergy(irs, r, s);
        CHECK(std::abs(energy - 1.0) < 1e-3);
    }

    AudioBuffers buffers(8, 8, 512);
    buffers.fillNoise(3);
    double energy = 0.0;
    for (int i = 0; i < 400; ++i)
    {
        engine.process(buffers.in.data(), buffers.out.data(), 512);
        energy += buffers.outputEnergy();
    }
    CHECK(energy > 0.0);
    CHECK(buffers.outputFinite());
}

// --------------------------------------------------------------------- callbacks and lifetime
TEST_CASE("stop() and the destructor from a callback do not deadlock", "[engine]")
{
    SECTION("stop() from a callback on the simulation thread fails, stop() outside works")
    {
        LogSink log;
        Engine engine(cpuConfig(2, 2, &log));
        engine.setScene(studio());
        engine.setSettings(quickSettings());
        setStereoEmitters(engine);
        std::atomic<int> stopResult { -1 };
        engine.setCallbacks([&](const EngineStatus&) { stopResult = engine.stop() ? 1 : 0; }, {});
        REQUIRE(engine.start());
        REQUIRE(waitFor([&] { return stopResult.load() != -1; }, 30.0));
        CHECK(stopResult == 0);
        CHECK(log.contains("stop() was called from a callback"));
        CHECK(engine.stop());
    }
    SECTION("the destructor from a callback on the simulation thread detaches the thread")
    {
        LogSink log;
        auto engine = std::make_unique<Engine>(cpuConfig(2, 2, &log));
        engine->setScene(studio());
        engine->setSettings(quickSettings());
        setStereoEmitters(*engine);
        std::atomic<bool> destroyed { false };
        std::atomic<int> callsAfter { 0 };
        engine->setCallbacks(
            [&](const EngineStatus&)
            {
                if (destroyed)
                    ++callsAfter;
            },
            [&](std::shared_ptr<const ImpulseResponseSet>)
            {
                engine.reset();
                destroyed = true;
            });
        REQUIRE(engine->start());
        REQUIRE(waitFor([&] { return destroyed.load(); }, 30.0));
        std::this_thread::sleep_for(std::chrono::milliseconds(200)); // the thread ends
        CHECK(callsAfter == 0);
        CHECK(log.contains("destroyed from a callback"));
    }
    SECTION("the destructor from a callback of simulate()")
    {
        auto engine = std::make_unique<Engine>(cpuConfig(2, 2));
        engine->setScene(studio());
        engine->setSettings(quickSettings());
        setStereoEmitters(*engine);
        std::atomic<int> statusCalls { 0 };
        engine->setCallbacks([&](const EngineStatus&) { ++statusCalls; },
                             [&](std::shared_ptr<const ImpulseResponseSet>) { engine.reset(); });
        Engine* raw = engine.get();
        const SimulationResult result = raw->simulate();
        CHECK(engine == nullptr);
        CHECK(result.status == SimulationStatus::Ready);
        CHECK(statusCalls == 0); // no callbacks after the destruction
    }
}

TEST_CASE("prepare() with a new rate from a callback of simulate() synthesises again, no deadlock",
          "[engine]")
{
    Engine engine(cpuConfig(2, 2));
    engine.setScene(studio());
    engine.setSettings(quickSettings());
    setStereoEmitters(engine);
    std::vector<double> rates;
    engine.setCallbacks({},
                        [&](std::shared_ptr<const ImpulseResponseSet> irs)
                        {
                            rates.push_back(irs->sampleRate);
                            if (rates.size() == 1)
                                CHECK(engine.prepare(96000.0, 512)); // re-entrant: simulate() runs
                        });
    const SimulationResult result = engine.simulate();
    CHECK(result.status == SimulationStatus::Ready);
    REQUIRE(rates.size() == 2);
    CHECK(rates[0] == 48000.0);
    CHECK(rates[1] == 96000.0);
    REQUIRE(engine.impulseResponses() != nullptr);
    CHECK(engine.impulseResponses()->sampleRate == 96000.0);
    CHECK(engine.status().traces == 1);
    CHECK(engine.status().syntheses == 2);
}

// ---------------------------------------------- exceptions in a pass (reviews R1-W1, R2-W1)
namespace
{
using engine::testing::FaultPoint;

enum class Fault
{
    BadAlloc,     // std::bad_alloc, as from a large IR or kernel allocation
    RuntimeError, // another std::exception
    Unknown       // not derived from std::exception: only catch (...) sees it
};

struct NotAStdException
{
};

/**
 * What the fault hook does at `point`: throw `fault` while armed, or pause the calling thread
 * while held (until held is cleared or the point moves). waitingAt is the point a thread waits
 * at (-1: none).
 */
struct FaultPlan
{
    std::atomic<FaultPoint> point { FaultPoint::Synthesis };
    std::atomic<Fault> fault { Fault::BadAlloc };
    std::atomic<bool> armed { false };
    std::atomic<bool> held { false };
    std::atomic<int> waitingAt { -1 };
    std::atomic<int> thrown { 0 };
};
FaultPlan faultPlan;

void faultHook(FaultPoint point)
{
    if (point != faultPlan.point.load())
        return;
    if (faultPlan.held.load())
    {
        faultPlan.waitingAt = static_cast<int>(point);
        while (faultPlan.held.load() && faultPlan.point.load() == point)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        faultPlan.waitingAt = -1;
        if (faultPlan.point.load() != point)
            return;
    }
    if (!faultPlan.armed.load())
        return;
    ++faultPlan.thrown;
    switch (faultPlan.fault.load())
    {
    case Fault::BadAlloc:
        throw std::bad_alloc();
    case Fault::RuntimeError:
        throw std::runtime_error("injected by the test");
    case Fault::Unknown:
        throw NotAStdException {};
    }
}

/**
 * Installs the hook for one test and removes it again, also after a failed REQUIRE. Declare it
 * after the Engine: it is destroyed first and so releases a held simulation thread before the
 * engine joins it.
 */
class ScopedFaultHook
{
public:
    explicit ScopedFaultHook(FaultPoint point, Fault fault = Fault::BadAlloc)
    {
        faultPlan.point = point;
        faultPlan.fault = fault;
        faultPlan.armed = false;
        faultPlan.held = false;
        faultPlan.waitingAt = -1;
        faultPlan.thrown = 0;
        engine::testing::setFaultHook(&faultHook);
    }
    ~ScopedFaultHook()
    {
        faultPlan.armed = false;
        faultPlan.held = false;
        engine::testing::setFaultHook(nullptr);
    }
    ScopedFaultHook(const ScopedFaultHook&) = delete;
    ScopedFaultHook& operator=(const ScopedFaultHook&) = delete;

    void arm(bool on) { faultPlan.armed = on; }
    void hold(bool on) { faultPlan.held = on; }
    /** Moves the hook to another point; a thread held at the old point goes on. */
    void moveTo(FaultPoint point) { faultPlan.point = point; }
    bool waitingAt(FaultPoint point) const { return faultPlan.waitingAt.load() == static_cast<int>(point); }
    int thrown() const { return faultPlan.thrown.load(); }
};

const char* nameOf(FaultPoint point)
{
    switch (point)
    {
    case FaultPoint::Inputs:
        return "copy of the inputs";
    case FaultPoint::Synthesis:
        return "synthesis";
    case FaultPoint::HandOver:
        return "IR sink (handOver)";
    case FaultPoint::Publish:
        return "publication";
    }
    return "?";
}

const char* nameOf(Fault fault)
{
    switch (fault)
    {
    case Fault::BadAlloc:
        return "std::bad_alloc";
    case Fault::RuntimeError:
        return "std::runtime_error";
    case Fault::Unknown:
        return "non-std exception";
    }
    return "?";
}

bool statusIs(const Engine& engine, SimulationStatus status)
{
    return engine.status().status == status;
}

bool readyAt(const Engine& engine, double sampleRate)
{
    const auto irs = engine.impulseResponses();
    return statusIs(engine, SimulationStatus::Ready) && irs != nullptr && irs->sampleRate == sampleRate;
}

/** Engine on the CPU with the stereo scene of the tests above. */
std::unique_ptr<Engine> stereoEngine(LogSink* log = nullptr)
{
    auto engine = std::make_unique<Engine>(cpuConfig(2, 2, log));
    engine->setScene(studio());
    engine->setSettings(quickSettings());
    setStereoEmitters(*engine);
    return engine;
}
} // namespace

TEST_CASE("An exception in the synthesis or the IR sink fails the pass; the engine recovers", "[engine]")
{
    const FaultPoint point = GENERATE(FaultPoint::Synthesis, FaultPoint::HandOver);
    const Fault fault = GENERATE(Fault::BadAlloc, Fault::RuntimeError, Fault::Unknown);
    INFO(nameOf(fault) << " in the " << nameOf(point));
    LogSink log;
    const auto engine = stereoEngine(&log);
    ScopedFaultHook hook(point, fault);

    // A pass on the simulation thread (runPass).
    REQUIRE(engine->start());
    REQUIRE(waitFor([&] { return readyAt(*engine, 48000.0); }, 30.0));
    hook.arm(true);
    setStereoEmitters(*engine, 0.2f);
    REQUIRE(waitFor([&] { return statusIs(*engine, SimulationStatus::Failed); }, 30.0));
    CHECK(hook.thrown() >= 1);
    CHECK(log.contains("The simulation pass failed with"));
    CHECK(engine->impulseResponses() == nullptr);
    CHECK(engine->tailSeconds() == 0.0);
    // The thread survived: the next change gives an IR again.
    hook.arm(false);
    setStereoEmitters(*engine, 0.4f);
    REQUIRE(waitFor([&] { return readyAt(*engine, 48000.0); }, 30.0));
    CHECK(engine->tailSeconds() > 0.0);
    REQUIRE(engine->stop());

    // The same pass in simulate() on the calling thread.
    hook.arm(true);
    const int before = hook.thrown();
    SimulationResult result = engine->simulate();
    CHECK(hook.thrown() > before);
    CHECK(result.status == SimulationStatus::Failed);
    CHECK(result.error.find("exception") != std::string::npos);
    CHECK(result.impulseResponses == nullptr);
    CHECK(engine->tailSeconds() == 0.0);
    hook.arm(false);
    result = engine->simulate();
    CHECK(result.status == SimulationStatus::Ready);
    CHECK(result.impulseResponses != nullptr);
}

TEST_CASE("An exception in the resynthesis after a rate change fails it; the engine recovers", "[engine]")
{
    const FaultPoint point = GENERATE(FaultPoint::Synthesis, FaultPoint::HandOver);
    const Fault fault = GENERATE(Fault::BadAlloc, Fault::Unknown);
    INFO(nameOf(fault) << " in the " << nameOf(point));
    LogSink log;
    const auto engine = stereoEngine(&log);
    ScopedFaultHook hook(point, fault);

    // The resynthesis on the simulation thread.
    REQUIRE(engine->start());
    REQUIRE(waitFor([&] { return readyAt(*engine, 48000.0); }, 30.0));
    hook.arm(true);
    REQUIRE(engine->prepare(96000.0, 512));
    REQUIRE(waitFor([&] { return statusIs(*engine, SimulationStatus::Failed); }, 30.0));
    CHECK(hook.thrown() >= 1);
    CHECK(log.contains("The resynthesis failed with"));
    CHECK(engine->impulseResponses() == nullptr);
    CHECK(engine->tailSeconds() == 0.0);
    hook.arm(false);
    setStereoEmitters(*engine, 0.2f);
    REQUIRE(waitFor([&] { return readyAt(*engine, 96000.0); }, 30.0));
    REQUIRE(engine->stop());

    // The resynthesis in prepare() on the calling thread (thread stopped).
    hook.arm(true);
    const int before = hook.thrown();
    CHECK(engine->prepare(48000.0, 512)); // the convolver is prepared, only the resynthesis fails
    CHECK(hook.thrown() > before);
    CHECK(statusIs(*engine, SimulationStatus::Failed));
    CHECK(engine->impulseResponses() == nullptr);
    CHECK(engine->tailSeconds() == 0.0);
    hook.arm(false);
    const SimulationResult result = engine->simulate();
    CHECK(result.status == SimulationStatus::Ready);
    REQUIRE(result.impulseResponses != nullptr);
    CHECK(result.impulseResponses->sampleRate == 48000.0);
}

TEST_CASE("An exception while copying the inputs for a pass fails it instead of ending the program", "[engine]")
{
    const Fault fault = GENERATE(Fault::BadAlloc, Fault::Unknown);
    INFO(nameOf(fault) << " in the " << nameOf(FaultPoint::Inputs));
    LogSink log;
    const auto engine = stereoEngine(&log);
    ScopedFaultHook hook(FaultPoint::Inputs, fault);

    REQUIRE(engine->start());
    REQUIRE(waitFor([&] { return readyAt(*engine, 48000.0); }, 30.0));
    hook.arm(true);
    setStereoEmitters(*engine, 0.2f);
    REQUIRE(waitFor([&] { return statusIs(*engine, SimulationStatus::Failed); }, 30.0));
    CHECK(hook.thrown() >= 1);
    CHECK(log.contains("Copying the inputs"));
    CHECK(engine->impulseResponses() == nullptr);
    CHECK(engine->tailSeconds() == 0.0);
    hook.arm(false);
    setStereoEmitters(*engine, 0.4f);
    REQUIRE(waitFor([&] { return readyAt(*engine, 48000.0); }, 30.0));
    CHECK(engine->stop());
}

// ------------------------------------------------ sample rate with the thread running (R2-W2)
TEST_CASE("A rate change with the thread running drops the tail and Ready until the IR at the new rate",
          "[engine]")
{
    const auto engine = stereoEngine();
    ScopedFaultHook hook(FaultPoint::Synthesis); // only pauses, never armed
    REQUIRE(engine->start());
    REQUIRE(waitFor([&] { return readyAt(*engine, 48000.0); }, 30.0));
    const double tail48 = engine->tailSeconds();
    REQUIRE(tail48 > 0.0);

    // The resynthesis at 96 kHz waits in the hook. The convolver was prepared again and plays
    // nothing, so the engine must report neither a tail nor Ready (the plugin keys its dry signal
    // and its status line on them).
    hook.hold(true);
    REQUIRE(engine->prepare(96000.0, 512));
    REQUIRE(waitFor([&] { return hook.waitingAt(FaultPoint::Synthesis); }, 30.0));
    CHECK(engine->tailSeconds() == 0.0);
    CHECK(statusIs(*engine, SimulationStatus::Computing));
    CHECK(engine->impulseResponses() == nullptr);
    AudioBuffers buffers(2, 2, 512);
    buffers.fillNoise(5);
    engine->process(buffers.in.data(), buffers.out.data(), 512);
    CHECK(buffers.outputEnergy() == 0.0); // no IR plays, as reported

    hook.hold(false);
    REQUIRE(waitFor([&] { return readyAt(*engine, 96000.0); }, 30.0));
    CHECK(std::abs(engine->tailSeconds() - tail48) <= 1.0 / 48000.0);
    CHECK(engine->status().traces == 1); // synthesised again, not traced again
    CHECK(engine->stop());
}

TEST_CASE("A rate change while a pass publishes its IR does not leave a stale Ready behind", "[engine]")
{
    const auto engine = stereoEngine();
    ScopedFaultHook hook(FaultPoint::Publish); // only pauses, never armed
    REQUIRE(engine->start());
    REQUIRE(waitFor([&] { return readyAt(*engine, 48000.0); }, 30.0));

    // A new pass has handed its 48 kHz IR to the convolver and waits before publishing it; then
    // the host prepares 96 kHz, which drops that IR again.
    hook.hold(true);
    setStereoEmitters(*engine, 0.2f);
    REQUIRE(waitFor([&] { return hook.waitingAt(FaultPoint::Publish); }, 30.0));
    REQUIRE(engine->prepare(96000.0, 512));
    // Release the pass, but hold the resynthesis that follows at 96 kHz.
    hook.moveTo(FaultPoint::Synthesis);
    REQUIRE(waitFor([&] { return hook.waitingAt(FaultPoint::Synthesis); }, 30.0));
    CHECK(engine->tailSeconds() == 0.0);
    CHECK(statusIs(*engine, SimulationStatus::Computing));
    CHECK(engine->impulseResponses() == nullptr);

    hook.hold(false);
    REQUIRE(waitFor([&] { return readyAt(*engine, 96000.0); }, 30.0));
    CHECK(engine->tailSeconds() > 0.0);
    CHECK(engine->stop());
}

// ------------------------------------------------------------------- NaN and Inf in the input
TEST_CASE("NaN or Inf in the input does not stick in the convolver; the output stays finite", "[engine]")
{
    const auto engine = stereoEngine();
    REQUIRE(engine->simulate().status == SimulationStatus::Ready);

    constexpr int kBlock = 512;
    AudioBuffers buffers(2, 2, kBlock);
    std::uint32_t seed = 100;
    std::size_t nonFinite = 0;
    const auto run = [&](int blocks, double& energy)
    {
        energy = 0.0;
        for (int b = 0; b < blocks; ++b)
        {
            buffers.fillNoise(seed++);
            engine->process(buffers.in.data(), buffers.out.data(), kBlock);
            for (const auto& channel : buffers.output)
                nonFinite += static_cast<std::size_t>(
                    std::count_if(channel.begin(), channel.end(), [](float v) { return !std::isfinite(v); }));
            energy += buffers.outputEnergy();
        }
    };

    double before = 0.0;
    double ignored = 0.0;
    run(80, ignored); // pick-up, warm-up (at most 2 x 16384 samples) and fade-in of the IR
    run(40, before);
    REQUIRE(nonFinite == 0);
    REQUIRE(before > 0.0);

    // One NaN and one +Inf in a block, then -Inf in a block longer than maxBlockSize (split into
    // pieces), then clean input for longer than the IR.
    AudioBuffers longBlock(2, 2, 3 * kBlock + 1);
    std::size_t heapCalls = 0;
    bool finiteAtOnce = true;
    buffers.fillNoise(seed++);
    buffers.input[0][100] = std::numeric_limits<float>::quiet_NaN();
    buffers.input[1][300] = std::numeric_limits<float>::infinity();
    longBlock.fillNoise(seed++);
    longBlock.input[1][kBlock + 7] = -std::numeric_limits<float>::infinity();
    {
        ScopedAllocationCounter counter;
        engine->process(buffers.in.data(), buffers.out.data(), kBlock);
        finiteAtOnce = buffers.outputFinite();
        engine->process(longBlock.in.data(), longBlock.out.data(), 3 * kBlock + 1);
        finiteAtOnce = finiteAtOnce && longBlock.outputFinite();
        heapCalls = counter.allocations() + counter.deallocations();
    }
    CHECK(finiteAtOnce);
    CHECK(heapCalls == 0);
    double after = 0.0;
    run(400, ignored);
    run(40, after);
    INFO("non-finite output samples " << nonFinite << ", energy of 40 blocks before " << before << ", after "
                                      << after);
    CHECK(nonFinite == 0);
    // The reverb goes on at the same level: the input history was cleared, not the IR.
    REQUIRE(after > 0.0);
    CHECK(std::abs(10.0 * std::log10(after / before)) < 1.0);

    // A NaN before the first IR (nothing plays yet) must not come out once the IR arrives.
    const auto fresh = stereoEngine();
    buffers.fillNoise(seed++);
    buffers.input[0][0] = std::numeric_limits<float>::quiet_NaN();
    fresh->process(buffers.in.data(), buffers.out.data(), kBlock);
    REQUIRE(fresh->simulate().status == SimulationStatus::Ready);
    bool finite = true;
    double energy = 0.0;
    for (int b = 0; b < 100; ++b)
    {
        buffers.fillNoise(seed++);
        fresh->process(buffers.in.data(), buffers.out.data(), kBlock);
        finite = finite && buffers.outputFinite();
        energy += buffers.outputEnergy();
    }
    CHECK(finite);
    CHECK(energy > 0.0);
}

// ------------------------------------------------------------------------------------- GPU
TEST_CASE("Device switch CPU <-> GPU at runtime", "[engine][gpu]")
{
    const auto gpu = firstGpu();
    if (!gpu)
        SKIP("no Vulkan GPU available");
    Engine engine(cpuConfig(2, 2));
    engine.setScene(studio());
    engine.setSettings(quickSettings());
    setStereoEmitters(engine);
    REQUIRE(engine.start());

    const auto readyOn = [&](const DeviceId& device, std::uint64_t afterTraces)
    {
        return waitFor(
            [&]
            {
                const EngineStatus status = engine.status();
                return status.status == SimulationStatus::Ready && status.traces > afterTraces
                       && status.activeDevice && status.activeDevice->id == device;
            },
            30.0);
    };
    CHECK(readyOn(DeviceId::cpu(), 0));
    std::uint64_t traces = engine.status().traces;
    CHECK(engine.setDevice(gpu->id));
    INFO("GPU " << gpu->name);
    CHECK(readyOn(gpu->id, traces));
    CHECK_FALSE(engine.status().fallbackActive);
    traces = engine.status().traces;
    CHECK(engine.setDevice(DeviceId::cpu()));
    CHECK(readyOn(DeviceId::cpu(), traces));
    CHECK_FALSE(engine.status().fallbackActive);
    CHECK(engine.stop());
}

TEST_CASE("A device loss in the middle of a GPU trace falls back to the CPU", "[engine][gpu]")
{
    const auto gpu = firstGpu();
    if (!gpu)
        SKIP("no Vulkan GPU available");
    LogSink log;
    EngineConfig config = cpuConfig(2, 2, &log);
    config.device = gpu->id;
    Engine engine(config);
    engine.setScene(studio());
    SimulationSettings settings;
    settings.rays = 4096; // several time slices: the loss hits after the first dispatch
    settings.bounces = 8;
    engine.setSettings(settings);
    setStereoEmitters(engine);

    VulkanRaytracer::setSimulatedDeviceLossAfterChunks(1);
    const SimulationResult result = engine.simulate();
    VulkanRaytracer::setSimulatedDeviceLossAfterChunks(-1);
    INFO(result.error);
    CHECK(result.status == SimulationStatus::Ready);
    const EngineStatus status = engine.status();
    CHECK(status.fallbackActive);
    REQUIRE(status.activeDevice.has_value());
    CHECK(status.activeDevice->kind == DeviceKind::Cpu);
    CHECK(log.contains("device lost"));
    CHECK(log.contains("Falling back to the CPU"));
    CHECK(status.traces == 1);

    // Choosing the GPU again re-creates it.
    REQUIRE(engine.setDevice(DeviceId::cpu()));
    REQUIRE(engine.setDevice(gpu->id));
    const SimulationResult again = engine.simulate();
    CHECK(again.status == SimulationStatus::Ready);
    REQUIRE(engine.status().activeDevice.has_value());
    CHECK(engine.status().activeDevice->id == gpu->id);
    CHECK_FALSE(engine.status().fallbackActive);
}

TEST_CASE("GPU dispatches run in short time slices; the result does not depend on the slicing",
          "[engine][gpu]")
{
    const auto mesh = studio();
    VulkanRaytracer raytracer;
    prepareRaytracer(raytracer, *mesh);
    if (raytracer.info().kind == DeviceKind::DiscreteGpu)
        CHECK((raytracer.getSceneMemoryFlags() & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0);
    CHECK_FALSE(raytracer.setDispatchTargetSeconds(0.0));
    CHECK_FALSE(raytracer.setDispatchTargetSeconds(1.0));
    CHECK(raytracer.getDispatchTargetSeconds() == VulkanRaytracer::kDefaultDispatchTargetSeconds);

    EmitterTypeSetup types;
    types.outputType = OutputType::SpeakerBox;
    types.inputType = InputType::Ears;
    TraceRequest request;
    request.emitters = makeEmitterLayout(types);
    request.raysPerSource = kMaxRayCount;
    request.maxBounces = kMaxRayBounces;
    request.maxSeconds = 2.0;

    const EnergyResponse sliced = traceOrFail(raytracer, request);
    const DispatchStats normal = raytracer.getLastDispatchStats();
    INFO("default: " << normal.dispatches << " dispatches, longest " << normal.longestDispatchSeconds
                     << " s, largest " << normal.largestDispatchRays << " rays");
    // The first slice has 256 rays and each one grows at most 4x: 16384 rays need >= 4 dispatches
    // (without slices the tap capacity alone would give 2).
    CHECK(normal.dispatches >= 4);
    CHECK(normal.largestDispatchRays <= raytracer.getLastChunkPlan().raysPerChunk);
    CHECK(normal.longestDispatchSeconds < 1.0); // far below the Windows TDR of 2 s

    REQUIRE(raytracer.setDispatchTargetSeconds(0.0005));
    const EnergyResponse fine = traceOrFail(raytracer, request);
    const DispatchStats many = raytracer.getLastDispatchStats();
    INFO("0.5 ms target: " << many.dispatches << " dispatches, longest " << many.longestDispatchSeconds << " s");
    CHECK(many.dispatches > normal.dispatches);

    std::printf("Time slices on %s: default target %d dispatches (largest %lld rays, longest %.4f s, "
                "total %.4f s); 0.5 ms target %d dispatches (longest %.4f s)\n",
                raytracer.getDeviceName().c_str(), normal.dispatches,
                static_cast<long long>(normal.largestDispatchRays), normal.longestDispatchSeconds,
                normal.totalDispatchSeconds, many.dispatches, many.longestDispatchSeconds);

    REQUIRE(sliced.energy.size() == fine.energy.size());
    double maxRelative = 0.0;
    for (std::size_t i = 0; i < sliced.energy.size(); ++i)
    {
        const double a = sliced.energy[i];
        const double b = fine.energy[i];
        if (a != b)
            maxRelative = std::max(maxRelative, std::abs(a - b) / std::max(std::abs(a), std::abs(b)));
    }
    CHECK(maxRelative < 1e-5);
    for (std::size_t i = 0; i < sliced.direct.size(); ++i)
        CHECK(sliced.direct[i].energy == fine.direct[i].energy);
}

// ----------------------------------------------------------------------- source slots (P3-02)
namespace
{
/** Main SpeakerBox -> Ears plus sidechain n + 1 of the given type (nullopt: off); 8 slots. */
EmitterLayout slottedStereo(const std::array<std::optional<OutputType>, 3>& sidechains)
{
    MultiSourceSetup setup;
    setup.receiverAndMain.outputType = OutputType::SpeakerBox;
    setup.receiverAndMain.inputType = InputType::Ears;
    const EmitterPose poses[3] = { { { -2.0f, 1.5f, 1.5f }, 90.0f, 0.0f },
                                   { { -2.0f, 1.5f, -1.5f }, 90.0f, 0.0f },
                                   { { 0.0f, 1.5f, -2.0f }, 45.0f, 0.0f } };
    for (std::size_t n = 0; n < sidechains.size(); ++n)
        if (sidechains[n])
            setup.groups[n + 1] = { true, *sidechains[n], poses[n], {} };
    return makeSlottedEmitterLayout(setup);
}
} // namespace

TEST_CASE("Source slots: inactive slots cost no trace and stay silent, every group gets the energy 1",
          "[engine][sources]")
{
    Engine engine(cpuConfig(kMaxSources, 2));
    engine.setScene(studio());
    engine.setSettings(quickSettings());
    const EmitterLayout layout = slottedStereo({ OutputType::Vocal, std::nullopt, std::nullopt });
    REQUIRE(layout.slots.size() == static_cast<std::size_t>(kMaxSources));

    // One slot per source, at least one active, groups 0 .. kMaxSources - 1, every emitter valid.
    CHECK_FALSE(engine.setEmitters(layout.sources, layout.receivers,
                                   std::span<const SourceSlot>(layout.slots).first(kMaxSources - 1)));
    CHECK_FALSE(engine.setEmitters(layout.sources, layout.receivers,
                                   std::vector<SourceSlot>(layout.slots.size(), SourceSlot { false, 0 })));
    auto badGroup = layout.slots;
    badGroup[5].group = kMaxSources;
    CHECK_FALSE(engine.setEmitters(layout.sources, layout.receivers, badGroup));
    auto brokenInactive = layout.sources;
    brokenInactive[7].position.x = std::nanf("");
    CHECK_FALSE(engine.setEmitters(brokenInactive, layout.receivers, layout.slots));
    auto ownGroup = layout.slots;
    ownGroup[2].group = kMaxSources - 1; // a group of its own is allowed
    CHECK(engine.setEmitters(layout.sources, layout.receivers, ownGroup));

    // 3 of 8 slots active: 3 sources traced; the 5 inactive paths are null IRs.
    REQUIRE(engine.setEmitters(layout.sources, layout.receivers, layout.slots));
    const std::uint64_t before = engine::testing::tracedSources();
    const SimulationResult three = engine.simulate();
    INFO(three.error);
    REQUIRE(three.status == SimulationStatus::Ready);
    CHECK(engine::testing::tracedSources() - before == 3);
    const ImpulseResponseSet& irs = *three.impulseResponses;
    REQUIRE(irs.numSources == kMaxSources);
    REQUIRE(irs.numReceivers == 2);
    for (int r = 0; r < 2; ++r)
    {
        INFO("receiver " << r);
        CHECK(std::abs(pathEnergy(irs, r, 0) + pathEnergy(irs, r, 1) - 1.0) < 1e-3); // main input
        CHECK(std::abs(pathEnergy(irs, r, 2) - 1.0) < 1e-3);                         // sidechain 1
        for (int slot = 3; slot < kMaxSources; ++slot)
            CHECK(pathEnergy(irs, r, slot) == 0.0);
    }

    // All 8 slots active (three SpeakerBox sidechains): 8 sources traced, in proportion to the slots.
    const EmitterLayout full = slottedStereo({ OutputType::SpeakerBox, OutputType::SpeakerBox, OutputType::SpeakerBox });
    REQUIRE(engine.setEmitters(full.sources, full.receivers, full.slots));
    const std::uint64_t beforeFull = engine::testing::tracedSources();
    REQUIRE(engine.simulate().status == SimulationStatus::Ready);
    CHECK(engine::testing::tracedSources() - beforeFull == 8);
    CHECK(engine.status().traces == 2);
}

TEST_CASE("Source slots with the thread running: an inactive slot may move; active sources, flags and groups trace again",
          "[engine][sources]")
{
    Engine engine(cpuConfig(kMaxSources, 2));
    engine.setScene(studio());
    engine.setSettings(quickSettings());
    EmitterLayout layout = slottedStereo({ OutputType::Vocal, std::nullopt, std::nullopt });
    REQUIRE(engine.setEmitters(layout.sources, layout.receivers, layout.slots));
    REQUIRE(engine.start());

    std::uint64_t traces = 0;
    const auto tracedAgain = [&]
    {
        const bool again = waitFor(
            [&]
            {
                const EngineStatus status = engine.status();
                return status.traces > traces && status.status == SimulationStatus::Ready;
            },
            30.0);
        traces = engine.status().traces;
        return again;
    };
    const auto notTraced = [&]
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        return engine.status().traces == traces;
    };
    const auto apply = [&] { REQUIRE(engine.setEmitters(layout.sources, layout.receivers, layout.slots)); };
    REQUIRE(tracedAgain());
    CHECK(traces == 1);

    layout.sources[3].position.x += 1.0f; // the inactive second slot of the vocal sidechain
    apply();
    CHECK(notTraced());
    layout.sources[2].position.x += 0.5f; // the active vocal sidechain
    apply();
    CHECK(tracedAgain());
    layout.slots[3].active = true; // a slot gets active
    apply();
    CHECK(tracedAgain());
    layout.slots[3].group = 2; // an active slot changes its group (normalisation)
    apply();
    CHECK(tracedAgain());
    apply(); // nothing changed
    CHECK(notTraced());
    CHECK(engine.stop());
}

// ------------------------------------------------------------------------- idle load (P3-02)
TEST_CASE("Idle load: with a finished IR the simulation thread sleeps without a timer (<= 2 wake-ups in 1 s)",
          "[engine][idle]")
{
    Engine engine(cpuConfig(2, 2));
    engine.setScene(studio());
    engine.setSettings(quickSettings());
    setStereoEmitters(engine);
    std::atomic<int> irCalls { 0 };
    engine.setCallbacks({}, [&](std::shared_ptr<const ImpulseResponseSet>) { ++irCalls; });
    REQUIRE(engine.start());
    REQUIRE(waitFor([&] { return irCalls.load() == 1 && engine.status().status == SimulationStatus::Ready; }, 30.0));

    const auto wakeupsInOneSecond = []
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(200)); // a timed wait still running ends
        const std::uint64_t before = engine::testing::simulationWakeups();
        std::this_thread::sleep_for(std::chrono::seconds(1));
        return engine::testing::simulationWakeups() - before;
    };

    // 1) The IR waits for the audio thread: one kernel set alive, nothing to free.
    const std::uint64_t pending = wakeupsInOneSecond();
    UNSCOPED_INFO("wake-ups in 1 s, IR pending: " << pending);
    CHECK(pending <= 2);

    // 2) The audio plays it, a move brings a second IR. While the old set fades out the thread
    //    polls to free it; with one set left it sleeps again.
    AudioBuffers buffers(2, 2, 512);
    buffers.fillNoise(5);
    const auto play = [&]
    {
        for (int i = 0; i < 20; ++i)
            engine.process(buffers.in.data(), buffers.out.data(), 512);
    };
    play();
    setStereoEmitters(engine, 0.3f);
    REQUIRE(waitFor(
        [&]
        {
            play();
            return irCalls.load() == 2 && engine.status().liveKernelSets == 1;
        },
        30.0));
    const std::uint64_t played = wakeupsInOneSecond();
    UNSCOPED_INFO("wake-ups in 1 s, IR playing: " << played);
    CHECK(played <= 2);
    CHECK(engine.status().liveKernelSets == 1);

    // 3) A change still wakes the sleeping thread at once.
    setStereoEmitters(engine, 0.6f);
    CHECK(waitFor(
        [&]
        {
            play();
            return irCalls.load() == 3;
        },
        30.0));
    CHECK(engine.stop());
}

TEST_CASE("Idle load without process() calls: a second kernel set that outlives any switch stretches the poll "
          "to 1 s, a change still wakes at once (R4a-M3)",
          "[engine][idle]")
{
    Engine engine(cpuConfig(2, 2));
    engine.setScene(studio());
    engine.setSettings(quickSettings());
    setStereoEmitters(engine);
    std::atomic<int> irCalls { 0 };
    engine.setCallbacks({}, [&](std::shared_ptr<const ImpulseResponseSet>) { ++irCalls; });
    REQUIRE(engine.start());
    REQUIRE(waitFor([&] { return irCalls.load() == 1 && engine.status().status == SimulationStatus::Ready; }, 30.0));

    AudioBuffers buffers(2, 2, 512);
    buffers.fillNoise(7);
    const auto play = [&](int blocks)
    {
        for (int i = 0; i < blocks; ++i)
            engine.process(buffers.in.data(), buffers.out.data(), 512);
    };
    play(20); // the first IR takes over at once (no input history yet)
    REQUIRE(waitFor([&] { return engine.status().liveKernelSets == 1; }, 5.0));

    // The host stops calling process() (muted track, suspended plugin); a move brings a second IR
    // that waits for the audio thread, so two kernel sets stay alive.
    setStereoEmitters(engine, 0.3f);
    REQUIRE(waitFor([&] { return irCalls.load() == 2 && engine.status().status == SimulationStatus::Ready; }, 30.0));
    CHECK(engine.status().liveKernelSets == 2);

    // 1) The longest switch (warm-up at 44.1 kHz plus crossfade) ends after about 0.77 s with a
    //    processing audio thread; about 1 s later the poll has stretched to 1 s (before the fix:
    //    every 40 ms, about 50 wake-ups in 2 s).
    std::this_thread::sleep_for(std::chrono::milliseconds(2500));
    const std::uint64_t before = engine::testing::simulationWakeups();
    std::this_thread::sleep_for(std::chrono::seconds(2));
    const std::uint64_t stretched = engine::testing::simulationWakeups() - before;
    UNSCOPED_INFO("wake-ups in 2 s, second set waiting for process(): " << stretched);
    CHECK(stretched <= 4);
    CHECK(engine.status().liveKernelSets == 2);

    // 2) A change still wakes the thread at once (not after the stretched poll) and is traced.
    const std::uint64_t beforeChange = engine::testing::simulationWakeups();
    const Clock::time_point changedAt = Clock::now();
    setStereoEmitters(engine, 0.6f);
    REQUIRE(waitFor([&] { return engine::testing::simulationWakeups() > beforeChange; }, 2.0));
    const double wakeDelay = std::chrono::duration<double>(Clock::now() - changedAt).count();
    UNSCOPED_INFO("wake-up after the change: " << wakeDelay << " s");
    CHECK(wakeDelay < 0.2);
    REQUIRE(waitFor([&] { return irCalls.load() == 3; }, 30.0));

    // 3) The host processes again: the switch runs and the old set is freed.
    CHECK(waitFor(
        [&]
        {
            play(4);
            return engine.status().liveKernelSets == 1;
        },
        5.0));
    CHECK(engine.stop());
}

// ------------------------------------------------------------- active inputs (R4a-M1, P3-08b)
namespace
{
// Largest deviation of out[r][0 .. length) from the direct convolution of the inputs in `inputs`
// (bit s = source s) with the IR set, relative to the peak of that convolution.
double deviationFromDirect(const ImpulseResponseSet& irs, const AudioBuffers& buffers, std::uint32_t inputs,
                           int length, double& peak)
{
    double worst = 0.0;
    peak = 0.0;
    for (int r = 0; r < irs.numReceivers; ++r)
        for (int n = 0; n < length; ++n)
        {
            double expected = 0.0;
            for (int s = 0; s < irs.numSources; ++s)
            {
                if ((inputs & (1u << s)) == 0)
                    continue;
                const float* h = irs.path(r, s);
                const float* x = buffers.input[static_cast<std::size_t>(s)].data();
                for (int k = 0; k <= n && k < irs.length; ++k)
                    expected += static_cast<double>(h[k]) * x[n - k];
            }
            peak = std::max(peak, std::abs(expected));
            worst = std::max(worst, std::abs(expected - buffers.output[static_cast<std::size_t>(r)][static_cast<std::size_t>(n)]));
        }
    return peak > 0.0 ? worst / peak : 1.0;
}
} // namespace

TEST_CASE("prepare() with other active inputs at the same rate: no resynthesis, the IR plays on from the first "
          "sample, a source without an input is silent (R4a-M1)",
          "[engine][inputs]")
{
    EngineConfig config = cpuConfig(kMaxSources, 2);
    config.activeInputs = 0x03; // the main group only: sidechain 1 (slot 2) has no input yet
    Engine engine(config);
    engine.setScene(studio());
    engine.setSettings(quickSettings());
    const EmitterLayout layout = slottedStereo({ OutputType::Vocal, std::nullopt, std::nullopt });
    REQUIRE(engine.setEmitters(layout.sources, layout.receivers, layout.slots));
    const SimulationResult result = engine.simulate();
    INFO(result.error);
    REQUIRE(result.status == SimulationStatus::Ready);
    const auto irs = engine.impulseResponses();
    REQUIRE(irs != nullptr);
    REQUIRE(pathEnergy(*irs, 0, 2) > 0.0); // the sidechain is traced, it only lacks an input

    constexpr int kLength = 4096;
    AudioBuffers buffers(kMaxSources, 2, kLength);
    const auto playAll = [&]
    {
        for (int pos = 0; pos < kLength; pos += 512)
        {
            const float* in[kMaxSources] {};
            float* out[2] { buffers.out[0] + pos, buffers.out[1] + pos };
            for (int s = 0; s < kMaxSources; ++s)
                in[s] = buffers.in[static_cast<std::size_t>(s)] + pos;
            engine.process(in, out, 512);
        }
    };

    // The first IR takes over at once (no input history): from the first sample the convolution of
    // the main group alone, although every input carries noise.
    buffers.fillNoise(11);
    playAll();
    double peak = 0.0;
    const double mainOnly = deviationFromDirect(*irs, buffers, 0x03, kLength, peak);
    UNSCOPED_INFO("main group only: deviation " << mainOnly << " of the peak " << peak);
    CHECK(peak > 0.0);
    CHECK(mainOnly <= 1.0e-3);

    // Invalid masks change nothing.
    CHECK_FALSE(engine.prepare(48000.0, 512, 0u));
    CHECK_FALSE(engine.prepare(48000.0, 512, 0x100u)); // only bits from numSources on

    // Sidechain 1 gets an input: same rate, so no new pass and no new kernel set; the input history
    // is forgotten (as reset()) and the IR plays on from the first sample, now with slot 2.
    const EngineStatus before = engine.status();
    const std::uint64_t audible = engine.audibleIrSerial();
    REQUIRE(engine.prepare(48000.0, 512, 0x07));
    buffers.fillNoise(12);
    playAll();
    CHECK(engine.impulseResponses() == irs);
    CHECK(engine.audibleIrSerial() == audible);
    CHECK(engine.status().syntheses == before.syntheses);
    CHECK(engine.status().traces == before.traces);
    const double withSidechain = deviationFromDirect(*irs, buffers, 0x07, kLength, peak);
    UNSCOPED_INFO("with sidechain 1: deviation " << withSidechain << " of the peak " << peak);
    CHECK(withSidechain <= 1.0e-3);

    // prepare() without a mask keeps the inputs.
    REQUIRE(engine.prepare(48000.0, 256));
    buffers.fillNoise(13);
    engine.reset();
    playAll();
    CHECK(deviationFromDirect(*irs, buffers, 0x07, kLength, peak) <= 1.0e-3);

    // A new rate prepares from scratch with the mask: the IR is synthesised again (here on the
    // calling thread, no thread runs).
    const std::uint64_t synthesesBefore = engine.status().syntheses;
    REQUIRE(engine.prepare(96000.0, 512, 0x03));
    CHECK(engine.status().syntheses == synthesesBefore + 1);
    CHECK(engine.impulseResponses() != irs);

    // The configuration must name a source.
    EngineConfig none = cpuConfig(2, 1);
    none.activeInputs = 0x04;
    CHECK_THROWS_AS(Engine(none), std::invalid_argument);
}

TEST_CASE("stop() and start() with unchanged inputs keep the IR and Ready and do not trace again (P3-Q12)",
          "[engine][idle]")
{
    Engine engine(cpuConfig(2, 2));
    engine.setScene(studio());
    engine.setSettings(quickSettings());
    setStereoEmitters(engine);
    REQUIRE(engine.start());
    REQUIRE(waitFor([&] { return engine.status().status == SimulationStatus::Ready; }, 30.0));
    const auto ir = engine.impulseResponses();
    REQUIRE(ir != nullptr);
    REQUIRE(engine.status().traces == 1);

    for (int restart = 1; restart <= 2; ++restart)
    {
        INFO("restart " << restart);
        CHECK(engine.stop());
        REQUIRE(engine.start());
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const EngineStatus status = engine.status();
        CHECK(status.traces == 1);
        CHECK(status.status == SimulationStatus::Ready);
        CHECK(engine.impulseResponses() == ir);
    }

    // A change after the restart traces again (the device was freed with the thread).
    setStereoEmitters(engine, 0.3f);
    CHECK(waitFor(
        [&]
        {
            const EngineStatus status = engine.status();
            return status.traces == 2 && status.status == SimulationStatus::Ready;
        },
        30.0));
    CHECK(engine.impulseResponses() != ir);
    CHECK(engine.stop());
    // simulate() after stop() as well.
    CHECK(engine.simulate().status == SimulationStatus::Ready);
    CHECK(engine.status().traces == 3);
}

// ------------------------------------------------------------------------ IR serials (P3-05)
namespace
{
/** Serials the IR callback reported (publishedIrSerial() inside the callback); any thread. */
struct SerialLog
{
    std::mutex mutex;
    std::vector<std::uint64_t> reported;

    /** Declare the log before the engine: the callback may run until the engine is destroyed. */
    void attach(Engine& engine)
    {
        engine.setCallbacks({},
                            [this, &engine](std::shared_ptr<const ImpulseResponseSet>)
                            {
                                const std::uint64_t serial = engine.publishedIrSerial();
                                const std::lock_guard<std::mutex> lock(mutex);
                                reported.push_back(serial);
                            });
    }
    std::vector<std::uint64_t> all()
    {
        const std::lock_guard<std::mutex> lock(mutex);
        return reported;
    }
    std::size_t count()
    {
        const std::lock_guard<std::mutex> lock(mutex);
        return reported.size();
    }
    /** 0 or a serial the IR callback has reported already. */
    bool published(std::uint64_t serial)
    {
        const std::lock_guard<std::mutex> lock(mutex);
        return serial == 0 || std::find(reported.begin(), reported.end(), serial) != reported.end();
    }
};

/**
 * Plays the role of the audio thread for a 2 x 2 engine: process() in blocks of 512, then
 * audibleIrSerial(). Keeps every new value in `seen` and counts values the IR callback had not
 * reported at that moment.
 */
struct SerialWatch
{
    AudioBuffers buffers { 2, 2, 512 };
    std::vector<std::uint64_t> seen { 0 };
    int unpublished = 0;
    std::uint64_t unpublishedValue = 0;

    SerialWatch() { buffers.fillNoise(21); }

    std::uint64_t play(Engine& engine, SerialLog& log, int blocks)
    {
        for (int i = 0; i < blocks; ++i)
        {
            engine.process(buffers.in.data(), buffers.out.data(), 512);
            const std::uint64_t serial = engine.audibleIrSerial();
            if (!log.published(serial))
            {
                ++unpublished;
                unpublishedValue = serial;
            }
            if (serial != seen.back())
                seen.push_back(serial);
        }
        return seen.back();
    }
    /** Plays until audibleIrSerial() == serial, at most 4 s of audio at 48 kHz. */
    bool playUntil(Engine& engine, SerialLog& log, std::uint64_t serial)
    {
        for (int i = 0; i < 375; ++i)
            if (play(engine, log, 1) == serial)
                return true;
        return false;
    }
};
} // namespace

TEST_CASE("IR serials: two quick changes give two serials; the audible serial skips a replaced IR, else follows both",
          "[engine][serial]")
{
    SerialLog log;
    const auto engine = stereoEngine();
    log.attach(*engine);
    SerialWatch watch;
    CHECK(engine->publishedIrSerial() == 0);
    CHECK(engine->audibleIrSerial() == 0);

    SECTION("The first IR is replaced before the audio thread takes it (simulation thread)")
    {
        REQUIRE(engine->start());
        REQUIRE(waitFor([&] { return log.count() == 1; }, 30.0));
        setStereoEmitters(*engine, 0.3f); // no audio in between: the first set still waits
        REQUIRE(waitFor([&] { return log.count() == 2 && statusIs(*engine, SimulationStatus::Ready); }, 30.0));
        const std::vector<std::uint64_t> serials = log.all();
        REQUIRE(serials.size() == 2);
        CHECK(serials[0] > 0);
        CHECK(serials[1] > serials[0]);
        CHECK(engine->publishedIrSerial() == serials[1]);
        CHECK(engine->audibleIrSerial() == 0); // nothing played yet
        CHECK(watch.playUntil(*engine, log, serials[1]));
        CHECK(watch.seen == std::vector<std::uint64_t> { 0, serials[1] });
        CHECK(engine->stop());
    }
    SECTION("The audio thread plays the first IR before the second arrives (simulate())")
    {
        REQUIRE(engine->simulate().status == SimulationStatus::Ready);
        REQUIRE(log.count() == 1);
        const std::uint64_t first = log.all()[0];
        CHECK(first > 0);
        CHECK(watch.playUntil(*engine, log, first));
        setStereoEmitters(*engine, 0.3f);
        REQUIRE(engine->simulate().status == SimulationStatus::Ready);
        const std::vector<std::uint64_t> serials = log.all();
        REQUIRE(serials.size() == 2);
        CHECK(serials[1] > first);
        CHECK(engine->publishedIrSerial() == serials[1]);
        CHECK(engine->audibleIrSerial() == first); // the new set is not taken before process()
        CHECK(watch.playUntil(*engine, log, serials[1]));
        CHECK(watch.seen == std::vector<std::uint64_t> { 0, first, serials[1] });
    }
    INFO("unpublished serial " << watch.unpublishedValue);
    CHECK(watch.unpublished == 0);
}

TEST_CASE("IR serials under stress: the audio thread sees only serials the IR callback reported, never falling",
          "[engine][serial]")
{
    SerialLog log;
    const auto engine = stereoEngine();
    log.attach(*engine);
    REQUIRE(engine->start());

    std::atomic<bool> audioRuns { true };
    std::atomic<int> unpublished { 0 };
    std::atomic<int> falling { 0 };
    std::atomic<std::uint64_t> lastSeen { 0 };
    std::thread audioThread(
        [&]
        {
            AudioBuffers buffers(2, 2, 1024);
            buffers.fillNoise(9);
            std::mt19937 random(13);
            std::uniform_int_distribution<int> blockSize(1, 1024);
            std::uint64_t previous = 0;
            while (audioRuns.load())
            {
                engine->process(buffers.in.data(), buffers.out.data(), blockSize(random));
                const std::uint64_t serial = engine->audibleIrSerial();
                if (!log.published(serial))
                    ++unpublished;
                if (serial < previous)
                    ++falling;
                previous = serial;
                lastSeen = serial;
            }
        });

    // Changes every 30 ms for at least 1.5 s and until kIrs IRs were reported, at most 30 s (P3-17:
    // waits for the IRs instead of counting them in a fixed time; an unoptimised build needs about
    // a second per pass).
    constexpr std::size_t kIrs = 4;
    const auto start = Clock::now();
    const auto busy = [&]
    {
        const auto elapsed = Clock::now() - start;
        return elapsed < std::chrono::seconds(30) && (elapsed < std::chrono::milliseconds(1500) || log.count() < kIrs);
    };
    for (int i = 1; busy(); ++i)
    {
        setStereoEmitters(*engine, 0.02f * static_cast<float>(i % 40));
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    // The last reported IR becomes audible.
    const bool settled = waitFor(
        [&]
        {
            const std::vector<std::uint64_t> serials = log.all();
            return statusIs(*engine, SimulationStatus::Ready) && !serials.empty() && lastSeen.load() == serials.back();
        },
        30.0);
    audioRuns = false;
    audioThread.join();
    CHECK(engine->stop());

    const std::vector<std::uint64_t> serials = log.all();
    INFO("IR callbacks " << serials.size() << ", last serial " << (serials.empty() ? 0 : serials.back())
                         << ", last audible " << lastSeen.load());
    CHECK(serials.size() >= kIrs);
    CHECK(std::adjacent_find(serials.begin(), serials.end(), [](std::uint64_t a, std::uint64_t b) { return b <= a; })
          == serials.end());
    CHECK(settled);
    CHECK(unpublished.load() == 0);
    CHECK(falling.load() == 0);
}

TEST_CASE("IR serials: an IR whose publication fails never shows up as audible, also not after a newer IR",
          "[engine][serial]")
{
    SerialLog log;
    const auto engine = stereoEngine();
    log.attach(*engine);
    ScopedFaultHook hook(FaultPoint::Publish, Fault::RuntimeError);
    SerialWatch watch;
    REQUIRE(engine->start());
    REQUIRE(waitFor([&] { return log.count() == 1 && statusIs(*engine, SimulationStatus::Ready); }, 30.0));
    const std::uint64_t first = log.all()[0];
    REQUIRE(watch.playUntil(*engine, log, first));

    // A pass hands its IR to the convolver and waits before publishing it. The audio thread
    // goes on: after the longest warm-up and the crossfade the new kernels play, unpublished.
    hook.hold(true);
    setStereoEmitters(*engine, 0.2f);
    REQUIRE(waitFor([&] { return hook.waitingAt(FaultPoint::Publish); }, 30.0));
    watch.play(*engine, log, 2 * Convolver::kMaxWarmUpSamples / 512 + 20);
    CHECK(engine->audibleIrSerial() == first);

    // The publication fails (Failed, silence handed over); the audio thread stalls meanwhile, so
    // the failed kernels still play while a newer IR is published.
    hook.arm(true);
    hook.hold(false);
    REQUIRE(waitFor([&] { return statusIs(*engine, SimulationStatus::Failed); }, 30.0));
    hook.arm(false);
    CHECK(hook.thrown() == 1);
    setStereoEmitters(*engine, 0.4f);
    REQUIRE(waitFor([&] { return log.count() == 2 && statusIs(*engine, SimulationStatus::Ready); }, 30.0));
    const std::uint64_t newer = log.all()[1];
    CHECK(newer > first + 1); // the failed publication used up a serial
    CHECK(engine->audibleIrSerial() == first);

    CHECK(watch.playUntil(*engine, log, newer));
    CHECK(watch.seen == std::vector<std::uint64_t> { 0, first, newer });
    INFO("unpublished serial " << watch.unpublishedValue);
    CHECK(watch.unpublished == 0);
    CHECK(engine->stop());
}

TEST_CASE("IR serials: audibleIrSerial() reaches an IR only after its IR callback has returned", "[engine][serial]")
{
    const auto engine = stereoEngine();
    AudioBuffers buffers(2, 2, 512);
    buffers.fillNoise(31);
    struct Seen
    {
        std::uint64_t published;
        std::uint64_t audible;
    };
    std::vector<Seen> inCallback;
    engine->setCallbacks({},
                         [&](std::shared_ptr<const ImpulseResponseSet>)
                         {
                             // The audio thread plays the new kernels in (longest warm-up plus
                             // crossfade) while the callback still runs.
                             for (int i = 0; i < 2 * Convolver::kMaxWarmUpSamples / 512 + 20; ++i)
                                 engine->process(buffers.in.data(), buffers.out.data(), 512);
                             inCallback.push_back({ engine->publishedIrSerial(), engine->audibleIrSerial() });
                         });
    REQUIRE(engine->simulate().status == SimulationStatus::Ready);
    CHECK(engine->audibleIrSerial() == engine->publishedIrSerial());
    setStereoEmitters(*engine, 0.3f);
    REQUIRE(engine->simulate().status == SimulationStatus::Ready);
    REQUIRE(inCallback.size() == 2);
    CHECK(inCallback[0].published > 0);
    CHECK(inCallback[0].audible == 0);                       // the first IR plays, not reported yet
    CHECK(inCallback[1].published > inCallback[0].published);
    CHECK(inCallback[1].audible == inCallback[0].published); // the second plays, the first is reported
    CHECK(engine->audibleIrSerial() == inCallback[1].published);
}

// ------------------------------------------------------- memory budget, occupied paths (P3-05)
namespace
{
constexpr int kBudgetPaths = kMaxSources * 2; // the 8 x 2 engine below: 16 configured paths

/** Plan P3-05 step 3: kIrCopies IR sets of all 16 paths plus kMaxLiveKernelSets sets of the occupied ones. */
std::size_t budgetUse(int occupiedPaths, int length)
{
    return static_cast<std::size_t>(Engine::kIrCopies) * kBudgetPaths * static_cast<std::size_t>(length) * sizeof(float)
           + static_cast<std::size_t>(Engine::kMaxLiveKernelSets) * Convolver::kernelSetBytes(occupiedPaths, length);
}

/** Longest length in [0, upTo] whose budgetUse() fits into `budget`. */
int longestFitting(int occupiedPaths, std::size_t budget, int upTo)
{
    int fits = 0;
    int tooLong = upTo + 1;
    while (tooLong - fits > 1)
    {
        const int middle = fits + (tooLong - fits) / 2;
        (budgetUse(occupiedPaths, middle) <= budget ? fits : tooLong) = middle;
    }
    return fits;
}

EngineConfig budgetConfig(std::size_t budget)
{
    EngineConfig config = cpuConfig(kMaxSources, 2);
    config.sampleRate = 192000.0;
    config.memoryBudgetBytes = budget;
    return config;
}

SimulationResult simulateLayout(Engine& engine, const EmitterLayout& layout)
{
    engine.setScene(studio());
    engine.setSettings(quickSettings());
    REQUIRE(engine.setEmitters(layout.sources, layout.receivers, layout.slots));
    return engine.simulate();
}

int activeSlots(const EmitterLayout& layout)
{
    return static_cast<int>(std::count_if(layout.slots.begin(), layout.slots.end(),
                                          [](const SourceSlot& slot) { return slot.active; }));
}

/** Paths of the set with a non-zero sample (the ones a sparse kernel set stores). */
int nonZeroPaths(const ImpulseResponseSet& irs)
{
    int count = 0;
    for (int r = 0; r < irs.numReceivers; ++r)
        for (int s = 0; s < irs.numSources; ++s)
        {
            const float* h = irs.path(r, s);
            count += std::any_of(h, h + irs.length, [](float v) { return v != 0.0f; }) ? 1 : 0;
        }
    return count;
}
} // namespace

TEST_CASE("Memory budget with occupied paths: 8 x 2 at 192 kHz, 2 active slots keep the whole IR, 16 paths are shortened",
          "[engine]")
{
    const EmitterLayout two = slottedStereo({ std::nullopt, std::nullopt, std::nullopt });
    const EmitterLayout all = slottedStereo({ OutputType::SpeakerBox, OutputType::SpeakerBox, OutputType::SpeakerBox });
    REQUIRE(activeSlots(two) == 2); // 2 slots x 2 ears = 4 occupied paths
    REQUIRE(activeSlots(all) == 8); // 16 occupied paths

    // Natural lengths, with a budget that cuts nothing.
    int naturalTwo = 0;
    int naturalAll = 0;
    {
        Engine roomy(budgetConfig(std::size_t(1) << 30));
        const SimulationResult a = simulateLayout(roomy, two);
        INFO(a.error);
        REQUIRE(a.status == SimulationStatus::Ready);
        REQUIRE_FALSE(a.irTruncated);
        naturalTwo = a.impulseResponses->length;
        const SimulationResult b = simulateLayout(roomy, all);
        INFO(b.error);
        REQUIRE(b.status == SimulationStatus::Ready);
        REQUIRE_FALSE(b.irTruncated);
        naturalAll = b.impulseResponses->length;
    }

    // A budget between the needs of 4 and of 16 paths: with the occupied paths the 2-slot IR
    // fits; counted with all 16 configured paths (the budget before P3-05) it would be cut.
    const std::size_t budget = (budgetUse(4, naturalTwo) + budgetUse(kBudgetPaths, naturalAll)) / 2;
    INFO("natural lengths " << naturalTwo << " / " << naturalAll << " samples, budget " << budget << " bytes");
    REQUIRE(budgetUse(4, naturalTwo) <= budget);
    REQUIRE(budgetUse(kBudgetPaths, naturalTwo) > budget);
    REQUIRE(budgetUse(kBudgetPaths, naturalAll) > budget);

    Engine engine(budgetConfig(budget));
    const SimulationResult a = simulateLayout(engine, two);
    INFO(a.error);
    REQUIRE(a.status == SimulationStatus::Ready);
    const ImpulseResponseSet& irsTwo = *a.impulseResponses;
    CHECK(nonZeroPaths(irsTwo) == 4);
    CHECK_FALSE(a.irTruncated);
    CHECK_FALSE(engine.status().irTruncated);
    CHECK(budgetUse(4, irsTwo.length) <= budget);
    CHECK(budgetUse(kBudgetPaths, irsTwo.length) > budget); // longer than all 16 paths would allow

    const SimulationResult b = simulateLayout(engine, all);
    INFO(b.error);
    REQUIRE(b.status == SimulationStatus::Ready);
    const ImpulseResponseSet& irsAll = *b.impulseResponses;
    CHECK(nonZeroPaths(irsAll) == kBudgetPaths);
    CHECK(b.irTruncated);
    CHECK(engine.status().irTruncated);
    INFO("16-path IR " << irsAll.length << " samples");
    CHECK(irsAll.length == longestFitting(kBudgetPaths, budget, naturalAll));
    CHECK(budgetUse(kBudgetPaths, irsAll.length) <= budget);
    CHECK(budgetUse(kBudgetPaths, irsAll.length + 1) > budget);
}
