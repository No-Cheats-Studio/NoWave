// Test hook of the engine (review R2-W1): white-box tests throw (or pause) at fixed points of a
// simulation pass to prove that an exception there fails the pass instead of ending the program.
// Private to nowave_engine and its tests. Production code never installs a hook; without one a
// point costs a single atomic load (simulation side only, never the audio thread).
#pragma once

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
} // namespace nowave::engine::testing
