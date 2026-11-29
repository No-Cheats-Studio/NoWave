#include "support/Shoebox.h"

#include <cmath>

namespace nowave::test
{
double Shoebox::volume() const noexcept
{
    return static_cast<double>(sizeX) * sizeY * sizeZ;
}

double Shoebox::surface() const noexcept
{
    return 2.0 * (static_cast<double>(sizeX) * sizeY + static_cast<double>(sizeX) * sizeZ
                  + static_cast<double>(sizeY) * sizeZ);
}

std::array<std::array<float, 3>, 8> Shoebox::vertices() const noexcept
{
    std::array<std::array<float, 3>, 8> corners {};
    for (int i = 0; i < 8; ++i)
        corners[static_cast<std::size_t>(i)] = { (i & 1) ? sizeX : 0.0f, (i & 2) ? sizeY : 0.0f,
                                                 (i & 4) ? sizeZ : 0.0f };
    return corners;
}

const std::array<std::array<std::uint32_t, 3>, 12>& Shoebox::triangles() noexcept
{
    // Walls as quads {0,1,3,2} (z = 0), {4,5,7,6} (z = Z), {0,1,5,4} (y = 0), {2,3,7,6} (y = Y),
    // {0,2,6,4} (x = 0), {1,3,7,5} (x = X); each quad split into (q0,q1,q2) and (q0,q2,q3).
    static const std::array<std::array<std::uint32_t, 3>, 12> tris { {
        { 0, 1, 3 }, { 0, 3, 2 }, { 4, 5, 7 }, { 4, 7, 6 }, { 0, 1, 5 }, { 0, 5, 4 },
        { 2, 3, 7 }, { 2, 7, 6 }, { 0, 2, 6 }, { 0, 6, 4 }, { 1, 3, 7 }, { 1, 7, 5 },
    } };
    return tris;
}

double sabineRt60(double volume, double surface, double absorption) noexcept
{
    return 0.161 * volume / (surface * absorption);
}

double eyringRt60(double volume, double surface, double absorption) noexcept
{
    return 0.161 * volume / (-surface * std::log(1.0 - absorption));
}
} // namespace nowave::test
