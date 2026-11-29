#include <nowave/synthesis/LevelNormalizer.h>

#include <cmath>

namespace nowave
{
void normalize(ImpulseResponseSet& irs, NormalizationMode mode)
{
    if (mode == NormalizationMode::None || irs.empty())
        return;

    for (int m = 0; m < irs.numReceivers; ++m)
    {
        double energy = 0.0;
        for (int k = 0; k < irs.numSources; ++k)
        {
            const float* p = irs.path(m, k);
            for (int n = 0; n < irs.length; ++n)
                energy += static_cast<double>(p[n]) * static_cast<double>(p[n]);
        }
        if (!(energy > 0.0))
            continue;
        const float scale = static_cast<float>(1.0 / std::sqrt(energy));
        for (int k = 0; k < irs.numSources; ++k)
        {
            float* p = irs.path(m, k);
            for (int n = 0; n < irs.length; ++n)
                p[n] *= scale;
        }
    }
}
} // namespace nowave
