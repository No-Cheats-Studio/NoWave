// Stub from P2-01; P2-05 implements the material distribution.
#include "generator/Distribution.h"

#include <string>

namespace nowave::generator
{
namespace
{
Diagnostic notImplemented(const char* function)
{
    return Diagnostic::error("not_implemented", "", std::string(function) + " is not implemented yet (P2-05)");
}
} // namespace

Result<DistributionResult> distribute(const SurfaceGrid&, std::span<const ResolvedShare>, std::span<const WallInfo>,
                                      double, uint64_t)
{
    return Result<DistributionResult>::failure(notImplemented("distribute"));
}
} // namespace nowave::generator
