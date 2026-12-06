#include "support/Schroeder.h"

#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>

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

OctaveBandFilter octaveBandFilter(double centre, double sampleRate)
{
    constexpr int kOrder = 4;
    const double fs2 = 2.0 * sampleRate;
    const double wl = fs2 * std::tan(std::numbers::pi * centre / std::numbers::sqrt2 / sampleRate);
    const double wh = fs2 * std::tan(std::numbers::pi * centre * std::numbers::sqrt2 / sampleRate);
    const double bw = wh - wl;
    std::complex<double> denominator = 1.0;
    OctaveBandFilter filter;
    std::size_t next = 0;
    for (int k = 0; k < kOrder; ++k)
    {
        // Analog low-pass pole, transformed to the band pass (two poles) and to z.
        const std::complex<double> p = std::polar(1.0, std::numbers::pi * (2.0 * k + kOrder + 1) / (2.0 * kOrder));
        const std::complex<double> a = p * (bw / 2.0);
        const std::complex<double> d = std::sqrt(a * a - wl * wh);
        for (const std::complex<double> s : { a + d, a - d })
        {
            denominator *= fs2 - s;
            const std::complex<double> z = (fs2 + s) / (fs2 - s);
            if (z.imag() > 0.0 && next < filter.sections.size())
                filter.sections[next++] = { -2.0 * z.real(), std::norm(z) };
        }
    }
    filter.gain = std::real(std::pow(bw, kOrder) * std::pow(fs2, kOrder) / denominator);
    return filter;
}

double OctaveBandFilter::magnitude(double frequency, double sampleRate) const
{
    const std::complex<double> z1 = std::polar(1.0, -2.0 * std::numbers::pi * frequency / sampleRate);
    std::complex<double> h = gain;
    for (const Section& s : sections)
        h *= (1.0 - z1 * z1) / (1.0 + s.a1 * z1 + s.a2 * z1 * z1);
    return std::abs(h);
}

std::vector<float> OctaveBandFilter::apply(std::span<const float> x) const
{
    std::vector<double> y(x.size());
    for (std::size_t i = 0; i < x.size(); ++i)
        y[i] = gain * static_cast<double>(x[i]);
    for (const Section& s : sections)
    {
        double z1 = 0.0, z2 = 0.0; // transposed direct form II
        for (double& v : y)
        {
            const double in = v;
            const double out = in + z1;
            z1 = z2 - s.a1 * out;
            z2 = -in - s.a2 * out;
            v = out;
        }
    }
    std::vector<float> result(y.size());
    for (std::size_t i = 0; i < y.size(); ++i)
        result[i] = static_cast<float>(y[i]);
    return result;
}

std::vector<float> octaveBand(std::span<const float> x, double centre, double sampleRate)
{
    return octaveBandFilter(centre, sampleRate).apply(x);
}

double octaveBandT30(std::span<const float> ir, double centre, double sampleRate)
{
    const std::vector<float> band = octaveBand(ir, centre, sampleRate);
    return measureRt60(std::span<const float>(band), sampleRate, -5.0, -35.0);
}
} // namespace nowave::test
