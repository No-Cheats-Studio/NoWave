// JUCE adapter (NoWave::juce, phase-1 P11, phase-3 P3-07): plugin parameters -> engine inputs.
#pragma once

#include <nowave/engine/Engine.h>
#include <nowave/engine/SimulationSetup.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>

namespace nowave::juce_adapter
{
/**
 * Polls the plugin parameters and hands changes to the engine:
 * parameters -> Setup -> EmitterLayout with the 8 source slots (makeSlottedEmitterLayout) and
 * SimulationSettings -> Engine::setEmitters(sources, receivers, slots) / Engine::setSettings. The
 * engine must have kMaxSources sources (EngineAudioBridge).
 *
 * The setup provider must be lock-free and allocation-free on the reading side (the plugin reads
 * its parameter atomics). Polling runs on an own low-rate thread between start() and stop(), not on
 * the message thread, so it works while the host's message thread is busy and in tests without a
 * message loop; the engine adds its own debounce (40 ms) and change thresholds (1 cm, 1 degree).
 * Only changed values are pushed. Idle load (review R2-5b, P3-Q12): after kIdleAfter without a
 * change the thread polls every kIdlePeriod instead of every `period`; the next change brings the
 * short period back. Between stop() and start() no thread runs.
 */
class ParameterBridge
{
public:
    /** The plugin's setup: main input, receiver and ray settings, plus the sidechains. */
    struct Setup
    {
        SimulationSetup main;
        /** Sidechain n in groups[n] (n = 1..3); groups[0] is not used (see MultiSourceSetup). */
        std::array<SourceGroupSetup, kMaxSourceGroups> groups {};
    };
    using SetupProvider = std::function<Setup()>;
    /** A provider of the main input and receiver only (every sidechain off). */
    using MainSetupProvider = std::function<SimulationSetup()>;

    static constexpr std::chrono::milliseconds kDefaultPeriod { 20 };
    static constexpr std::chrono::milliseconds kIdlePeriod { 100 };
    static constexpr std::chrono::milliseconds kIdleAfter { 1000 };

    /** Pushes the current setup once; polling starts with start(). `engine` must outlive the bridge. */
    ParameterBridge(Engine& engine, SetupProvider provider, std::chrono::milliseconds period = kDefaultPeriod);
    ParameterBridge(Engine& engine, MainSetupProvider provider, std::chrono::milliseconds period = kDefaultPeriod);
    /** Stops and joins the polling thread. */
    ~ParameterBridge();

    ParameterBridge(const ParameterBridge&) = delete;
    ParameterBridge& operator=(const ParameterBridge&) = delete;

    /** Starts the polling thread; idempotent. Not real-time (control thread). */
    void start();
    /** Stops and joins the polling thread; idempotent. Not real-time (control thread). */
    void stop();
    bool isRunning() const noexcept { return running.load(std::memory_order_acquire); }

    /** Pushes the current setup now if it changed (any non-real-time thread). */
    void push();

    /** Wake-ups of the polling thread so far (idle load, tests). Any thread. */
    std::uint64_t wakeups() const noexcept { return wakeupCount.load(std::memory_order_relaxed); }
    /** The wake-ups after a wait of the short period and after one of the idle period (tests: the
     *  phases by the period the thread asked for, whatever the timer precision of the OS). */
    std::uint64_t busyWakeups() const noexcept { return busyWakeupCount.load(std::memory_order_relaxed); }
    std::uint64_t idleWakeups() const noexcept { return idleWakeupCount.load(std::memory_order_relaxed); }

    /** Engine inputs of a setup: 8 slots (makeSlottedEmitterLayout), ray values clamped. */
    static EmitterLayout emittersOf(const Setup& setup);
    /** emittersOf() with every sidechain off. */
    static EmitterLayout emittersOf(const SimulationSetup& setup);
    static SimulationSettings settingsOf(const SimulationSetup& setup) noexcept;

private:
    void run();
    bool pushChanged(); // true if something was handed to the engine

    Engine& engine;
    const SetupProvider provider;
    const std::chrono::milliseconds period;
    const std::chrono::milliseconds idlePeriod;

    std::mutex pushMutex; // serialises push() and guards the last pushed values
    bool pushedOnce = false;
    EmitterLayout lastEmitters;
    SimulationSettings lastSettings;
    std::atomic<std::int64_t> lastChange { 0 }; // steady_clock ticks of the latest change

    std::mutex lifecycleMutex; // serialises start() and stop()
    std::mutex threadMutex;
    std::condition_variable wake;
    bool stopping = false;
    std::thread thread;
    std::atomic<bool> running { false };
    std::atomic<std::uint64_t> wakeupCount { 0 };
    std::atomic<std::uint64_t> busyWakeupCount { 0 };
    std::atomic<std::uint64_t> idleWakeupCount { 0 };
};
} // namespace nowave::juce_adapter
