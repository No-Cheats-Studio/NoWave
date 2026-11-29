#include <nowave/synthesis/LevelNormalizer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>

namespace nowave
{
void normalize(ImpulseResponseSet& irs, NormalizationMode mode, std::span<const std::uint8_t> groupOfSource)
{
    if (!groupOfSource.empty() && groupOfSource.size() != static_cast<std::size_t>(std::max(irs.numSources, 0)))
        throw std::invalid_argument("nowave::normalize: groupOfSource needs one entry per source");
    if (mode == NormalizationMode::None || irs.empty())
        return;

    const auto groupOf = [&](int k) -> std::size_t
    { return groupOfSource.empty() ? 0 : groupOfSource[static_cast<std::size_t>(k)]; };
    constexpr std::size_t kGroups = std::size_t(std::numeric_limits<std::uint8_t>::max()) + 1;
    for (int m = 0; m < irs.numReceivers; ++m)
    {
        // Summed in the same order as before groups existed (sources, then samples), so a single
        // group gives the very same energy and scale.
        std::array<double, kGroups> energy {};
        for (int k = 0; k < irs.numSources; ++k)
        {
            double& sum = energy[groupOf(k)];
            const float* p = irs.path(m, k);
            for (int n = 0; n < irs.length; ++n)
                sum += static_cast<double>(p[n]) * static_cast<double>(p[n]);
        }
        for (int k = 0; k < irs.numSources; ++k)
        {
            const double groupEnergy = energy[groupOf(k)];
            if (!(groupEnergy > 0.0))
                continue;
            const float scale = static_cast<float>(1.0 / std::sqrt(groupEnergy));
            float* p = irs.path(m, k);
            for (int n = 0; n < irs.length; ++n)
                p[n] *= scale;
        }
    }
}
} // namespace nowave
