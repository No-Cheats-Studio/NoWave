// Test hooks of the engine (review R2-W1): white-box tests throw (or pause) at fixed points of a
// simulation pass to prove that an exception there fails the pass instead of ending the program.
// Private to nowave_engine and its tests. Production code never installs a hook; without one a
// point costs a single atomic load (simulation side only, never the audio thread).
//
// Counters (phase 3, P3-02): the simulation threads count how often they wake up (idle load,
// review R2-5b) and how many sources they hand to the raytracer (inactive slots are not traced).
// Counting only, process-wide, one relaxed atomic increment per event; safe in release builds.
#pragma once

#include <cstdint>

namespace nowave::engine::testing
{
enum class FaultPoint
{
    Inputs,    // simulation thread: copy of the inputs for the next pass (SimulationLoop::run)
    Synthesis, // a pass or a resynthesis, right before the IR synthesis
    HandOver,  // the IR sink: AudioPath::handOver, before the kernels are built
    Publish    // after the sink accepted the kernels, before the IR and Ready are published
};

using FaultHook = void (*)(FaultPoint point);

/** Installs the hook (nullptr removes it). Any thread. */
void setFaultHook(FaultHook hook) noexcept;

/** Calls the installed hook, if any; throws whatever the hook throws. */
void injectFault(FaultPoint point);

/** A simulation thread returned from one of its waits (wake-up, timeout or spurious). */
void noteSimulationWakeup() noexcept;
/** Wake-ups of all simulation threads since the process started. Any thread. */
std::uint64_t simulationWakeups() noexcept;

/** A raytrace was started for `sources` sources (CPU or GPU, also the CPU retry after a GPU failure). */
void noteTracedSources(std::uint64_t sources) noexcept;
/** Sources handed to the raytracer since the process started, summed over all traces. Any thread. */
std::uint64_t tracedSources() noexcept;
} // namespace nowave::engine::testing
