// Stub from P2-01; P2-06 implements the placement.
#include "generator/Furnishing.h"

#include <string>

namespace nowave::generator
{
namespace
{
Diagnostic notImplemented(const char* function)
{
    return Diagnostic::error("not_implemented", "", std::string(function) + " is not implemented yet (P2-06)");
}
} // namespace

glm::dvec2 footprintHalfSize(const FurnitureItem&) noexcept
{
    return { 0.0, 0.0 };
}

double itemHeight(const FurnitureItem&) noexcept
{
    return 0.0;
}

FurnishingResult furnish(const FurnishingInput&, const FurnitureCatalogData&)
{
    FurnishingResult result;
    result.warnings.push_back(notImplemented("furnish"));
    result.warnings.back().severity = Diagnostic::Severity::Warning;
    return result;
}
} // namespace nowave::generator
