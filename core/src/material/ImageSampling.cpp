// Stub from P2-01; P2-04 implements image checks and periodic resampling.
#include "material/ImageSampling.h"

#include <string>
#include <utility>

namespace nowave::pbr
{
namespace
{
Diagnostic notImplemented(const char* function)
{
    return Diagnostic::error("not_implemented", "", std::string(function) + " is not implemented yet (P2-04)");
}
} // namespace

bool validateImage(const ImageView&, std::string_view pointer, std::vector<Diagnostic>& diagnostics)
{
    Diagnostic diagnostic = notImplemented("validateImage");
    diagnostic.path = std::string(pointer);
    diagnostics.push_back(std::move(diagnostic));
    return false;
}

std::vector<double> resampleChannel(const ImageView&, uint32_t, uint32_t)
{
    return {};
}
} // namespace nowave::pbr
