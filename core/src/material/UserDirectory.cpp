// Stub from P2-01; P2-02 implements the user folder helpers.
#include "material/UserDirectory.h"

namespace nowave::user_directory
{
namespace
{
Diagnostic notImplemented(const char* function)
{
    return Diagnostic::error("not_implemented", "", std::string(function) + " is not implemented yet (P2-02)");
}
} // namespace

std::optional<std::filesystem::path> defaultMaterialDirectory()
{
    return std::nullopt;
}

Result<std::string> readFileLimited(const std::filesystem::path&, std::size_t)
{
    return Result<std::string>::failure(notImplemented("readFileLimited"));
}

Result<std::filesystem::path> writeFileAtomic(const std::filesystem::path&, std::string_view, bool)
{
    return Result<std::filesystem::path>::failure(notImplemented("writeFileAtomic"));
}
} // namespace nowave::user_directory
