// Shared limits and basic types of the NoWave core.
// Frozen interface: changes only after agreement (phase-1 plan 3.2). The core extraction adds the
// simulation enums (OutputType, InputType, MicrophonePattern, SimulationStatus) and the ray limits
// here when it moves them out of the plugin's AcousticSimulation.h.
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
