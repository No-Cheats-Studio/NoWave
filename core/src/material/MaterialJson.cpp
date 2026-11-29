// Stub from P2-01; P2-02 implements material format JSON v1 on top of JsonGuard.
#include <nowave/material/MaterialJson.h>

#include <string>

namespace nowave
{
namespace
{
Diagnostic notImplemented(const char* function)
{
    return Diagnostic::error("not_implemented", "", std::string(function) + " is not implemented yet (P2-02)");
}
} // namespace

Result<MaterialDefinition> parseMaterialJson(std::string_view)
{
    return Result<MaterialDefinition>::failure(notImplemented("parseMaterialJson"));
}

std::string writeMaterialJson(const MaterialDefinition&)
{
    return {};
}
} // namespace nowave
