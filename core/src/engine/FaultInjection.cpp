#include "engine/FaultInjection.h"

#include <atomic>

namespace nowave::engine::testing
{
namespace
{
std::atomic<FaultHook> installedHook { nullptr };
std::atomic<std::uint64_t> wakeups { 0 };
std::atomic<std::uint64_t> traced { 0 };
} // namespace

void setFaultHook(FaultHook hook) noexcept
{
    installedHook.store(hook, std::memory_order_release);
}

void injectFault(FaultPoint point)
{
    if (const FaultHook hook = installedHook.load(std::memory_order_acquire))
        hook(point);
}

void noteSimulationWakeup() noexcept
{
    wakeups.fetch_add(1, std::memory_order_relaxed);
}

std::uint64_t simulationWakeups() noexcept
{
    return wakeups.load(std::memory_order_relaxed);
}

void noteTracedSources(std::uint64_t sources) noexcept
{
    traced.fetch_add(sources, std::memory_order_relaxed);
}

std::uint64_t tracedSources() noexcept
{
    return traced.load(std::memory_order_relaxed);
}
} // namespace nowave::engine::testing
