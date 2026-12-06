// Configuration, settings, status and callback types of nowave::Engine (phase-1 plan 3.3).
#pragma once

#include <nowave/ImpulseResponseSet.h>
#include <nowave/sim/Devices.h>
#include <nowave/synthesis/LevelNormalizer.h>
#include <nowave/types.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace nowave
{
/** Fixed configuration of an Engine. The Engine constructor rejects values out of range. */
struct EngineConfig
{
    double sampleRate = 48000.0;       // kMinSampleRate .. kMaxSampleRate (prepare() changes it)
    int maxBlockSize = 512;            // kMinBlockSize .. kMaxBlockSize (prepare() changes it)
    int numSources = 1;                // audio inputs, 1 .. kMaxSources
    int numReceivers = 1;              // audio outputs, 1 .. kMaxReceivers
    double maxIrSeconds = kMaxIrSeconds; // longest impulse response, (0, kMaxIrSeconds]
    /**
     * Sources with an audio input, bit s = source s (bits from numSources on are ignored, at least
     * one of the others must be set; prepare() may change it). The convolver keeps an FFT delay
     * line only for these, about 2 floats per IR sample each (with maxIrSeconds = 10 s about
     * 3.8 MB per source at 48 kHz); the input of the other sources is ignored and their paths
     * sound silent (review R4a-M1: the plugin gives the slots of a sidechain an input only while
     * its bus has channels). The IR set keeps numSources x numReceivers paths either way.
     */
    std::uint32_t activeInputs = ~std::uint32_t { 0 };
    /**
     * Memory of the impulse responses (decision E2, review R1-W4): the IR length is chosen so that
     * Engine::kIrCopies IR sets of numSources x numReceivers paths plus Engine::kMaxLiveKernelSets
     * kernel sets (partition spectra, about twice the IR size) of the occupied paths fit. Occupied
     * are the paths of the active sources to the receivers (P3-05); silent paths of inactive slots
     * or missing emitters cost no kernel memory. Longer IRs are shortened and flagged
     * (EngineStatus::irTruncated). The FFT delay lines of the convolver (activeInputs) are not
     * counted. Kernel
     * sets of an earlier IR with more occupied paths may stay alive beside the new ones until
     * their crossfade has ended.
     */
    std::size_t memoryBudgetBytes = std::size_t(1) << 30;
    NormalizationMode normalization = NormalizationMode::PerReceiver; // decision E1
    DeviceId device = DeviceId::automatic(); // "auto" | "cpu" | "gpu:<uuid>"
    int cpuThreads = 0;                      // CPU raytracer threads, 0 = default (decision E5)
    LogCallback log;                         // called on the thread that logs, never in process()
    /**
     * Crossfade from the old to the new IR, (0, kMaxCrossfadeSeconds] (ConvolverLimits, P5-06d).
     * The JUCE adapter uses 0.2 s and blends its routing along with it.
     */
    double crossfadeSeconds = kDefaultCrossfadeSeconds;
};

/** Raytracing settings; out-of-range values are clamped. */
struct SimulationSettings
{
    int rays = kDefaultRayCount;      // rays per source, kMinRayCount .. kMaxRayCount
    int bounces = kDefaultRayBounces; // reflections per ray, 0 .. kMaxRayBounces
    bool recordRayPaths = false;      // keep the ray segments for display (Engine::rayPaths())
};

/** Snapshot of the engine state (Engine::status()). */
struct EngineStatus
{
    SimulationStatus status = SimulationStatus::Idle;
    std::optional<DeviceInfo> activeDevice; // device of the last pass; nullopt before the first
    bool fallbackActive = false;            // the CPU replaces a GPU that was asked for, or that
                                            // "auto" found, but could not be used ("auto" without
                                            // a hardware GPU is no fallback)
    bool irTruncated = false;               // the current IR was shortened (length cap or budget)
    bool roomOpen = false;                  // the room of the last trace is not a closed, consistently
                                            // wound surface: no statistical late decay (R6-M1); false
                                            // until a trace has run and after setScene()
    std::uint64_t traces = 0;              // completed raytraces since construction
    std::uint64_t syntheses = 0;            // completed IR syntheses since construction
    int liveKernelSets = 0;                 // kernel sets alive (<= Engine::kMaxLiveKernelSets)
};

/** Result of the synchronous Engine::simulate(). */
struct SimulationResult
{
    SimulationStatus status = SimulationStatus::Failed;
    std::shared_ptr<const ImpulseResponseSet> impulseResponses; // set if status == Ready
    bool irTruncated = false;
    std::string error; // reason if status != Ready
};

/** Final status of every simulation pass. */
using StatusCallback = std::function<void(const EngineStatus&)>;
/** A new impulse-response set ([receiver][source], numReceivers x numSources of the config). */
using IrReadyCallback = std::function<void(std::shared_ptr<const ImpulseResponseSet>)>;
} // namespace nowave
