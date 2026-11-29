// Stub from P2-01; P2-06 implements the furniture triangles.
#include "generator/FurnitureGeometry.h"

namespace nowave::generator
{
uint32_t appendFurnitureGeometry(const FurnitureItem&, const glm::dvec3&, double, std::span<const uint32_t>,
                                 std::vector<Vertex>&, std::vector<Triangle>&)
{
    return 0;
}
} // namespace nowave::generator
