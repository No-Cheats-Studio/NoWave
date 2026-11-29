// Stub from P2-01; P2-04 implements the PBR estimate (plan 3.5).
#include <nowave/material/PbrEstimator.h>

#include <string>

namespace nowave
{
namespace
{
Diagnostic notImplemented(const char* function)
{
    return Diagnostic::error("not_implemented", "", std::string(function) + " is not implemented yet (P2-04)");
}
} // namespace

Result<PbrEstimate> estimateFromPbr(const PbrInput&, const MaterialClassDefaults&, std::string, std::string)
{
    return Result<PbrEstimate>::failure(notImplemented("estimateFromPbr"));
}

BandValues scatteringFromRoughness(double, const MaterialClassDefaults&) noexcept
{
    return {};
}
} // namespace nowave
