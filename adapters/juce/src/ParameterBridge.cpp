#include <nowave/juce/ParameterBridge.h>

#include <algorithm>

namespace nowave::juce_adapter
{
namespace
{
bool sameEmitter(const Emitter& a, const Emitter& b) noexcept
{
    return a.position == b.position && a.direction == b.direction && a.pattern == b.pattern;
}

bool sameEmitters(const std::vector<Emitter>& a, const std::vector<Emitter>& b) noexcept
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), sameEmitter);
}

bool sameSettings(const SimulationSettings& a, const SimulationSettings& b) noexcept
{
    return a.rays == b.rays && a.bounces == b.bounces && a.recordRayPaths == b.recordRayPaths;
}
} // namespace

ParameterBridge::ParameterBridge(Engine& target, SetupProvider setupProvider, std::chrono::milliseconds pollPeriod)
    : engine(target),
      provider(std::move(setupProvider)),
      period(std::max(pollPeriod, std::chrono::milliseconds(1)))
{
    push();
    thread = std::thread([this] { run(); });
}

ParameterBridge::~ParameterBridge()
{
    {
        const std::lock_guard<std::mutex> lock(threadMutex);
        stopping = true;
    }
    wake.notify_all();
    if (thread.joinable())
        thread.join();
}

EmitterLayout ParameterBridge::emittersOf(const SimulationSetup& setup)
{
    return makeEmitterLayout(setup);
}

SimulationSettings ParameterBridge::settingsOf(const SimulationSetup& setup) noexcept
{
    SimulationSettings settings;
    settings.rays = std::clamp(setup.rayCount, kMinRayCount, kMaxRayCount);
    settings.bounces = std::clamp(setup.rayBounces, 0, kMaxRayBounces);
    settings.recordRayPaths = setup.recordRayPaths;
    return settings;
}

void ParameterBridge::push()
{
    const SimulationSetup setup = provider ? provider() : SimulationSetup {};
    EmitterLayout emitters = emittersOf(setup);
    const SimulationSettings settings = settingsOf(setup);

    const std::lock_guard<std::mutex> lock(pushMutex);
    if (!pushedOnce || !sameSettings(settings, lastSettings))
    {
        engine.setSettings(settings);
        lastSettings = settings;
    }
    if (!pushedOnce || !sameEmitters(emitters.sources, lastEmitters.sources)
        || !sameEmitters(emitters.receivers, lastEmitters.receivers))
    {
        if (engine.setEmitters(emitters.sources, emitters.receivers))
            lastEmitters = std::move(emitters);
    }
    pushedOnce = true;
}

void ParameterBridge::run()
{
    std::unique_lock<std::mutex> lock(threadMutex);
    while (!wake.wait_for(lock, period, [this] { return stopping; }))
    {
        lock.unlock();
        try
        {
            push();
        }
        catch (...)
        {
            // An allocation failure here must not end the plugin; the next round tries again.
        }
        lock.lock();
    }
}
} // namespace nowave::juce_adapter
