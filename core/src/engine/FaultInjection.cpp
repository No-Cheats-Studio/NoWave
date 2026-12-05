#include "engine/FaultInjection.h"

#include <atomic>

namespace nowave::engine::testing
{
namespace
{
std::atomic<FaultHook> installedHook { nullptr };
std::atomic<std::uint64_t> wakeups { 0 };
std::atomic<std::uint64_t> inputChanges { 0 };
std::atomic<std::uint64_t> idleAfterChange { 0 }; // 1 + inputChanges at the latest idle moment, 0: none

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

void noteSimulationInput() noexcept
{
    inputChanges.fetch_add(1, std::memory_order_relaxed);
}

void noteSimulationIdle() noexcept
{
    // Both run under the input lock of the loop, so the count is exact.
    idleAfterChange.store(inputChanges.load(std::memory_order_relaxed) + 1, std::memory_order_release);
}

bool simulationIdle() noexcept
{
    const std::uint64_t idle = idleAfterChange.load(std::memory_order_acquire);
    return idle == inputChanges.load(std::memory_order_relaxed) + 1;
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
