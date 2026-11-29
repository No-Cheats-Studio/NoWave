#include "support/Schroeder.h"

#include <cmath>
#include <cstddef>

namespace nowave::test
{
std::vector<double> energyDecayCurveDb(std::span<const float> ir)
{
    std::vector<double> edc(ir.size());
    double sum = 0.0;
    for (std::size_t i = ir.size(); i-- > 0;)
    {
        sum += static_cast<double>(ir[i]) * ir[i];
        edc[i] = sum;
    }
    if (sum <= 0.0)
        return {};

    const double total = edc.front();
    for (double& value : edc)
        value = 10.0 * std::log10(value / total);
    return edc;
}

double measureRt60(std::span<const float> ir, double sampleRate, double startDb, double endDb)
{
    const std::vector<double> edcDb = energyDecayCurveDb(ir);
    if (edcDb.empty() || sampleRate <= 0.0)
        return -1.0;

    double n = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (std::size_t i = 0; i < edcDb.size(); ++i)
    {
        const double db = edcDb[i];
        if (db > startDb || db < endDb)
            continue;
        const double t = static_cast<double>(i) / sampleRate;
        n += 1;
        sx += t;
        sy += db;
        sxx += t * t;
        sxy += t * db;
    }
    if (n < 10)
        return -1.0;
    const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx); // dB per second
    return slope < 0.0 ? -60.0 / slope : -1.0;
}
} // namespace nowave::test
