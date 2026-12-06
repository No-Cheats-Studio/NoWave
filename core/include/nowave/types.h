// Shared limits and basic types of the NoWave core.
// Frozen interface: changes only after agreement (phase-1 plan 3.2).
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string_view>

namespace nowave
{
// Routing: up to 8 sources (emitters) and 8 receivers, i.e. at most 64 paths.
inline constexpr int kMaxSources = 8;
inline constexpr int kMaxReceivers = 8;

// Octave bands of the simulation (centre frequencies in Hz).
inline constexpr int kBandCount = 6;
inline constexpr std::array<float, kBandCount> kBandCenters { 125.0f, 250.0f, 500.0f,
                                                              1000.0f, 2000.0f, 4000.0f };

// Audio limits.
inline constexpr double kMaxIrSeconds = 10.0;
inline constexpr double kMinSampleRate = 44100.0;
inline constexpr double kMaxSampleRate = 192000.0;
inline constexpr int kMinBlockSize = 1;
inline constexpr int kMaxBlockSize = 8192;
// Crossfade of a kernel switch (ConvolverLimits, EngineConfig): default and longest (P5-06d).
inline constexpr double kDefaultCrossfadeSeconds = 0.025;
inline constexpr double kMaxCrossfadeSeconds = 1.0;

// Ray limits: rays per source and reflections per ray.
inline constexpr int kMinRayCount = 128;
inline constexpr int kDefaultRayCount = 1024;
inline constexpr int kMaxRayCount = 8192;
inline constexpr int kDefaultRayBounces = 10;
inline constexpr int kMaxRayBounces = 16;

// Emitter types of the plugin (phase 1: at most 2 sources x 2 receivers). The integer values are
// stored in plugin states and passed to the compute shader; do not reorder.
enum class OutputType : int32_t
{
    Vocal = 0,
    SpeakerBox = 1,
    PA = 2
};

enum class InputType : int32_t
{
    Microphone = 0,
    Ears = 1,
    PA = 2
};

enum class MicrophonePattern : int32_t
{
    Omnidirectional = 0,
    Cardioid = 1,
    Supercardioid = 2,
    FigureEight = 3
};

enum class SimulationStatus : int32_t
{
    Idle = 0,  // not started
    NoRoom,    // no valid room mesh
    NoDevice,  // no compute device (GPU) available
    Computing, // a simulation is running
    Ready,     // the last simulation produced an impulse response
    Failed     // the last simulation failed (see log)
};

enum class LogLevel : int32_t
{
    Debug = 0,
    Info,
    Warning,
    Error
};

/** Receives log messages from the core. Called on the thread that logs (never the audio thread). */
using LogCallback = std::function<void(LogLevel, std::string_view)>;
} // namespace nowave
