// Stub from P2-01; P2-05 implements the room shell.
#include "generator/RoomShell.h"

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

Result<ShellResult> buildRoomShell(const ShellInput&)
{
    return Result<ShellResult>::failure(notImplemented("buildRoomShell"));
}
} // namespace nowave::generator
