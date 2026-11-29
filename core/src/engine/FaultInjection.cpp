#include "engine/FaultInjection.h"

#include <atomic>

namespace nowave::engine::testing
{
namespace
{
std::atomic<FaultHook> installedHook { nullptr };
}

void setFaultHook(FaultHook hook) noexcept
{
    installedHook.store(hook, std::memory_order_release);
}

void injectFault(FaultPoint point)
{
    if (const FaultHook hook = installedHook.load(std::memory_order_acquire))
        hook(point);
}
} // namespace nowave::engine::testing
