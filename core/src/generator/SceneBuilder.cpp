// Stub from P2-01; P2-07 implements buildScene (shell + furnishing + overrides -> RoomMesh).
#include <nowave/generator/SceneBuilder.h>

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

Result<BuiltScene> buildScene(const SceneDocument&, const MaterialLibrary&)
{
    return Result<BuiltScene>::failure(notImplemented("buildScene"));
}
} // namespace nowave
