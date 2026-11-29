// Stub from P2-01; P2-07 implements scene format JSON v1 on top of JsonGuard.
#include <nowave/generator/SceneJson.h>

#include <string>

namespace nowave
{
namespace
{
Diagnostic notImplemented(const char* function)
{
    return Diagnostic::error("not_implemented", "", std::string(function) + " is not implemented yet (P2-07)");
}
} // namespace

Result<SceneDocument> parseSceneJson(std::string_view)
{
    return Result<SceneDocument>::failure(notImplemented("parseSceneJson"));
}

std::string writeSceneJson(const SceneDocument&, const MaterialLibrary&)
{
    return {};
}
} // namespace nowave
