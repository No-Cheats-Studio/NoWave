// Stub from P2-01; P2-05 implements the placement rules.
#include "generator/PlacementRules.h"

namespace nowave::generator
{
int ruleOrder(PlacementRule) noexcept
{
    return 0;
}

std::vector<std::size_t> rankCandidates(const SurfaceGrid&, const ResolvedShare&, std::span<const WallInfo>, double,
                                        SplitMix64&)
{
    return {};
}
} // namespace nowave::generator
