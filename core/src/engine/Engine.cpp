#include <nowave/engine/Engine.h>

#include "engine/AudioPath.h"
#include "engine/SimulationLoop.h"

#include <cmath>
#include <stdexcept>
#include <string>

namespace nowave
{
namespace
{
bool validRate(double sampleRate) noexcept
{
    return std::isfinite(sampleRate) && sampleRate >= kMinSampleRate && sampleRate <= kMaxSampleRate;
}

bool validBlockSize(int maxBlockSize) noexcept
{
    return maxBlockSize >= kMinBlockSize && maxBlockSize <= kMaxBlockSize;
}

// The active inputs among the first numSources sources (0 if none).
std::uint32_t inputsOf(std::uint32_t activeInputs, int numSources) noexcept
{
    return numSources >= 32 ? activeInputs : activeInputs & ((std::uint32_t { 1 } << numSources) - 1u);
}

void validate(const EngineConfig& config)
{
    if (!validRate(config.sampleRate))
        throw std::invalid_argument("nowave::Engine: sampleRate out of range");
    if (!validBlockSize(config.maxBlockSize))
        throw std::invalid_argument("nowave::Engine: maxBlockSize out of range");
    if (config.numSources < 1 || config.numSources > kMaxSources)
        throw std::invalid_argument("nowave::Engine: numSources out of range");
    if (config.numReceivers < 1 || config.numReceivers > kMaxReceivers)
        throw std::invalid_argument("nowave::Engine: numReceivers out of range");
    if (!std::isfinite(config.maxIrSeconds) || config.maxIrSeconds <= 0.0 || config.maxIrSeconds > kMaxIrSeconds)
        throw std::invalid_argument("nowave::Engine: maxIrSeconds out of range");
    if (config.cpuThreads < 0)
        throw std::invalid_argument("nowave::Engine: cpuThreads must not be negative");
    if (inputsOf(config.activeInputs, config.numSources) == 0)
        throw std::invalid_argument("nowave::Engine: activeInputs names none of the sources");
    if (!std::isfinite(config.crossfadeSeconds) || config.crossfadeSeconds <= 0.0
        || config.crossfadeSeconds > kMaxCrossfadeSeconds)
        throw std::invalid_argument("nowave::Engine: crossfadeSeconds out of range");
}

engine::AudioLayout layoutOf(const EngineConfig& config, double sampleRate, int maxBlockSize) noexcept
{
    return { sampleRate, maxBlockSize, config.numSources, config.numReceivers, config.maxIrSeconds,
             inputsOf(config.activeInputs, config.numSources), config.crossfadeSeconds };
}
} // namespace

Engine::Engine(EngineConfig config)
{
    validate(config);
    const engine::AudioLayout layout = layoutOf(config, config.sampleRate, config.maxBlockSize);
    audio = std::make_shared<engine::AudioPath>(layout);
    if (!audio->prepare(layout))
        throw std::invalid_argument("nowave::Engine: the convolver rejected the configuration");
    loop = std::make_shared<engine::SimulationLoop>(std::move(config), audio);
}

Engine::~Engine()
{
    // From a callback on the simulation thread the thread cannot be joined: it is detached and
    // keeps the loop and the audio path alive until the callback returns (phase-1 P09 step 6).
    loop->detach();
}

bool Engine::prepare(double sampleRate, int maxBlockSize)
{
    return prepare(sampleRate, maxBlockSize, audio->layout().activeInputs);
}

bool Engine::prepare(double sampleRate, int maxBlockSize, std::uint32_t activeInputs)
{
    if (!validRate(sampleRate) || !validBlockSize(maxBlockSize))
        return false;
    // Keep both alive: a callback of the resynthesis may destroy this engine.
    const auto keepAudio = audio;
    const auto keepLoop = loop;
    const engine::AudioLayout current = keepAudio->layout();
    const std::uint32_t inputs = inputsOf(activeInputs, current.numSources);
    if (inputs == 0)
        return false;
    if (keepAudio->isPrepared() && current.sampleRate == sampleRate)
    {
        // Other inputs at the same rate: new delay lines, the IR keeps playing (no resynthesis).
        if (inputs != current.activeInputs && !keepAudio->setActiveInputs(inputs))
            return false;
        keepAudio->setMaxBlockSize(maxBlockSize);
        return true;
    }
    engine::AudioLayout layout = current;
    layout.sampleRate = sampleRate;
    layout.maxBlockSize = maxBlockSize;
    layout.activeInputs = inputs;
    if (!keepAudio->prepare(layout))
    {
        keepLoop->log(LogLevel::Error, "NoWave: The convolver could not be prepared for "
                                           + std::to_string(sampleRate) + " Hz.");
        return false;
    }
    keepLoop->sampleRateChanged();
    return true;
}

void Engine::setScene(std::shared_ptr<const RoomMesh> scene)
{
    loop->setScene(std::move(scene));
}

bool Engine::setEmitters(std::span<const Emitter> sources, std::span<const Emitter> receivers)
{
    return loop->setEmitters(sources, receivers);
}

bool Engine::setEmitters(std::span<const Emitter> sources, std::span<const Emitter> receivers,
                         std::span<const SourceSlot> slots)
{
    return loop->setEmitters(sources, receivers, slots);
}

void Engine::setSettings(const SimulationSettings& settings)
{
    loop->setSettings(settings);
}

void Engine::setCallbacks(StatusCallback onStatus, IrReadyCallback onIrReady)
{
    loop->setCallbacks(std::move(onStatus), std::move(onIrReady));
}

bool Engine::start()
{
    return loop->start();
}

bool Engine::stop()
{
    return loop->stop();
}

SimulationResult Engine::simulate()
{
    const auto keepLoop = loop; // a callback may destroy this engine
    return keepLoop->simulate();
}

std::shared_ptr<const ImpulseResponseSet> Engine::impulseResponses() const
{
    return loop->impulseResponses();
}

std::shared_ptr<const std::vector<RaySegment>> Engine::rayPaths() const
{
    return loop->rayPaths();
}

EngineStatus Engine::status() const noexcept
{
    return loop->status();
}

std::vector<DeviceInfo> Engine::listDevices()
{
    return nowave::listDevices();
}

bool Engine::setDevice(const DeviceId& device)
{
    const bool available = resolveDevice(device, nowave::listDevices()).has_value();
    if (!available)
        loop->log(LogLevel::Warning, "NoWave: Device " + device.str()
                                         + " is not available; the automatic choice is used instead.");
    loop->setDevice(device);
    return available;
}

double Engine::tailSeconds() const noexcept
{
    return loop->tailSeconds();
}

std::uint64_t Engine::publishedIrSerial() const noexcept
{
    return loop->publishedIrSerial();
}

std::uint64_t Engine::audibleIrSerial() const noexcept
{
    return audio->audibleTag();
}

void Engine::process(const float* const* in, float* const* out, int numSamples) noexcept
{
    audio->process(in, out, numSamples);
}

void Engine::process(const float* const* in, float* const* out, int numSamples,
                     const ConvolverSwitchOutput& split) noexcept
{
    audio->process(in, out, numSamples, split);
}

void Engine::reset() noexcept
{
    audio->reset();
}
} // namespace nowave
