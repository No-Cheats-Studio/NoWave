// Test hooks of the engine (review R2-W1): white-box tests throw (or pause) at fixed points of a
// simulation pass to prove that an exception there fails the pass instead of ending the program.
// Private to nowave_engine and its tests. Production code never installs a hook; without one a
// point costs a single atomic load (simulation side only, never the audio thread).
//
// Counters (phase 3, P3-02): the simulation threads count how often they wake up (idle load,
// review R2-5b) and how many sources they hand to the raytracer (inactive slots are not traced).
// Counting only, process-wide, one relaxed atomic increment per event; safe in release builds.
// P3-17: they also count the input changes and note which of them a thread has fully handled, so
// that tests wait for an idle thread instead of guessing it from timings (one atomic operation per
// input change or idle moment, under the input lock).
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

/** An input of a simulation changed (scene, emitters, settings, device); under its input lock. */
void noteSimulationInput() noexcept;
/**
 * A simulation thread found no work due (no input change it has not taken, no resynthesis, no
 * stop) right before it waits, under its input lock: every change so far is taken and its pass is
 * over (P3-17).
 */
void noteSimulationIdle() noexcept;
/**
 * True while no input change came after the latest idle moment of a simulation thread, so the
 * thread has handled every change and waits. Process-wide: meant for tests with one engine. Any
 * thread; acquire order, so the caller also sees what the thread published before (status, IR).
 */
bool simulationIdle() noexcept;

/** A raytrace was started for `sources` sources (CPU or GPU, also the CPU retry after a GPU failure). */
void noteTracedSources(std::uint64_t sources) noexcept;
/** Sources handed to the raytracer since the process started, summed over all traces. Any thread. */
std::uint64_t tracedSources() noexcept;
} // namespace nowave::engine::testing
