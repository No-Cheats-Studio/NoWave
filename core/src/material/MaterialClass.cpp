// Stub from P2-01; P2-02 implements the class keys.
#include <nowave/material/MaterialClass.h>

namespace nowave
{
std::string_view toKey(MaterialClass) noexcept
{
    return {};
}

std::optional<MaterialClass> materialClassFromKey(std::string_view) noexcept
{
    return std::nullopt;
}
} // namespace nowave
