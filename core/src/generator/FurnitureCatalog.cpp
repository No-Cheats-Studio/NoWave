// Stub from P2-01; P2-06 implements the catalogue and styles (embedded furniture_data).
#include <nowave/generator/FurnitureCatalog.h>

#include "generator/Furnishing.h"

#include <string>

namespace nowave
{
std::span<const std::string_view> furnitureStyleKeys() noexcept
{
    return {};
}

std::span<const std::string_view> furnitureItemKeys() noexcept
{
    return {};
}
} // namespace nowave

namespace nowave::generator
{
namespace
{
Diagnostic notImplemented(const char* function)
{
    return Diagnostic::error("not_implemented", "", std::string(function) + " is not implemented yet (P2-06)");
}
} // namespace

Result<FurnitureCatalogData> parseFurnitureCatalog(std::string_view, std::string_view)
{
    return Result<FurnitureCatalogData>::failure(notImplemented("parseFurnitureCatalog"));
}

const FurnitureCatalogData& builtInFurnitureCatalog()
{
    static const FurnitureCatalogData catalog;
    return catalog;
}

const FurnitureItem* findFurnitureItem(const FurnitureCatalogData&, std::string_view) noexcept
{
    return nullptr;
}

const FurnitureStyle* findFurnitureStyle(const FurnitureCatalogData&, std::string_view) noexcept
{
    return nullptr;
}
} // namespace nowave::generator
