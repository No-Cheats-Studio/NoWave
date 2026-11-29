// Stub from P2-01; P2-04 implements the Frankot-Chellappa integration with PFFFT.
#include "material/NormalIntegration.h"

#include <string>

namespace nowave::pbr
{
namespace
{
Diagnostic notImplemented(const char* function)
{
    return Diagnostic::error("not_implemented", "", std::string(function) + " is not implemented yet (P2-04)");
}
} // namespace

Result<HeightField> integrateSlopes(std::span<const double>, std::span<const double>, uint32_t, double)
{
    return Result<HeightField>::failure(notImplemented("integrateSlopes"));
}
} // namespace nowave::pbr
