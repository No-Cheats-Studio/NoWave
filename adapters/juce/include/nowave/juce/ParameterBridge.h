// JUCE adapter (NoWave::juce, phase-1 P11): plugin parameters -> engine inputs.
#pragma once

#include <nowave/engine/Engine.h>
#include <nowave/engine/SimulationSetup.h>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace nowave::juce_adapter
{
/**
 * Polls the plugin parameters and hands changes to the engine:
 * parameters -> SimulationSetup -> EmitterLayout (makeEmitterLayout) and SimulationSettings ->
 * Engine::setEmitters / Engine::setSettings.
 *
 * The setup provider must be lock-free and allocation-free on the reading side (the plugin reads
 * its parameter atomics). Polling runs on an own low-rate thread (every `period`), not on the
 * message thread, so it works while the host's message thread is busy and in tests without a
 * message loop; the engine adds its own debounce (40 ms) and change thresholds (1 cm, 1 degree).
 * Only changed values are pushed.
 */
class ParameterBridge
{
public:
    using SetupProvider = std::function<SimulationSetup()>;

    /** Pushes the current setup once and starts polling. `engine` must outlive the bridge. */
    ParameterBridge(Engine& engine, SetupProvider provider,
                    std::chrono::milliseconds period = std::chrono::milliseconds(20));
    /** Stops and joins the polling thread. */
    ~ParameterBridge();

    ParameterBridge(const ParameterBridge&) = delete;
    ParameterBridge& operator=(const ParameterBridge&) = delete;

    /** Pushes the current setup now if it changed (any non-real-time thread). */
    void push();

    /** Engine inputs of a setup (types expanded by makeEmitterLayout, ray values clamped). */
    static EmitterLayout emittersOf(const SimulationSetup& setup);
    static SimulationSettings settingsOf(const SimulationSetup& setup) noexcept;

private:
    void run();

    Engine& engine;
    const SetupProvider provider;
    const std::chrono::milliseconds period;

    std::mutex pushMutex; // serialises push() and guards the last pushed values
    bool pushedOnce = false;
    EmitterLayout lastEmitters;
    SimulationSettings lastSettings;

    std::mutex threadMutex;
    std::condition_variable wake;
    bool stopping = false;
    std::thread thread;
};
} // namespace nowave::juce_adapter
