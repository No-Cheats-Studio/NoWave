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

std::int64_t now() noexcept
{
    return std::chrono::steady_clock::now().time_since_epoch().count();
}

ParameterBridge::SetupProvider mainOnly(ParameterBridge::MainSetupProvider provider)
{
    if (!provider)
        return {};
    return [main = std::move(provider)]
    {
        ParameterBridge::Setup setup;
        setup.main = main();
        return setup;
    };
}
} // namespace

ParameterBridge::ParameterBridge(Engine& target, SetupProvider setupProvider, std::chrono::milliseconds pollPeriod)
    : engine(target),
      provider(std::move(setupProvider)),
      period(std::max(pollPeriod, std::chrono::milliseconds(1))),
      idlePeriod(std::max(period, kIdlePeriod))
{
    push();
}

ParameterBridge::ParameterBridge(Engine& target, MainSetupProvider setupProvider, std::chrono::milliseconds pollPeriod)
    : ParameterBridge(target, mainOnly(std::move(setupProvider)), pollPeriod)
{
}

ParameterBridge::~ParameterBridge()
{
    stop();
}

void ParameterBridge::start()
{
    const std::lock_guard<std::mutex> lifecycle(lifecycleMutex);
    if (thread.joinable())
        return;
    {
        const std::lock_guard<std::mutex> lock(threadMutex);
        stopping = false;
    }
    thread = std::thread([this] { run(); });
    running.store(true, std::memory_order_release);
}

void ParameterBridge::stop()
{
    const std::lock_guard<std::mutex> lifecycle(lifecycleMutex);
    if (!thread.joinable())
        return;
    {
        const std::lock_guard<std::mutex> lock(threadMutex);
        stopping = true;
    }
    wake.notify_all();
    thread.join();
    running.store(false, std::memory_order_release);
}

EmitterLayout ParameterBridge::emittersOf(const Setup& setup)
{
    MultiSourceSetup sources;
    sources.groups = setup.groups;
    sources.receiverAndMain = setup.main;
    return makeSlottedEmitterLayout(sources);
}

EmitterLayout ParameterBridge::emittersOf(const SimulationSetup& setup)
{
    Setup only;
    only.main = setup;
    return emittersOf(only);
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
    pushChanged();
}

bool ParameterBridge::pushChanged()
{
    const Setup setup = provider ? provider() : Setup {};
    EmitterLayout emitters = emittersOf(setup);
    const SimulationSettings settings = settingsOf(setup.main);

    const std::lock_guard<std::mutex> lock(pushMutex);
    bool changed = false;
    if (!pushedOnce || !sameSettings(settings, lastSettings))
    {
        engine.setSettings(settings);
        lastSettings = settings;
        changed = true;
    }
    if (!pushedOnce || !sameEmitters(emitters.sources, lastEmitters.sources)
        || !sameEmitters(emitters.receivers, lastEmitters.receivers) || emitters.slots != lastEmitters.slots)
    {
        if (engine.setEmitters(emitters.sources, emitters.receivers, emitters.slots))
        {
            lastEmitters = std::move(emitters);
            changed = true;
        }
    }
    pushedOnce = true;
    if (changed)
        lastChange.store(now(), std::memory_order_relaxed);
    return changed;
}

void ParameterBridge::run()
{
    using Clock = std::chrono::steady_clock;
    const auto idleAfter = std::chrono::duration_cast<Clock::duration>(kIdleAfter).count();
    std::unique_lock<std::mutex> lock(threadMutex);
    for (;;)
    {
        const bool idle = now() - lastChange.load(std::memory_order_relaxed) >= idleAfter;
        const std::chrono::milliseconds wait = idle ? idlePeriod : period;
        if (wake.wait_for(lock, wait, [this] { return stopping; }))
            break;
        wakeupCount.fetch_add(1, std::memory_order_relaxed);
        (wait == period ? busyWakeupCount : idleWakeupCount).fetch_add(1, std::memory_order_relaxed);
        lock.unlock();
        try
        {
            pushChanged();
        }
        catch (...)
        {
            // An allocation failure here must not end the plugin; the next round tries again.
        }
        lock.lock();
    }
}
} // namespace nowave::juce_adapter
