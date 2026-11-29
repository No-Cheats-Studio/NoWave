#include "synthesis/OctaveFilterBank.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace nowave
{
namespace
{
std::vector<double> windowedSincLowPass(double cutoffCyclesPerSample, int numTaps)
{
    const int delay = (numTaps - 1) / 2;
    std::vector<double> h(static_cast<std::size_t>(numTaps));
    double sum = 0.0;
    for (int n = 0; n < numTaps; ++n)
    {
        const double x = 2.0 * cutoffCyclesPerSample * (n - delay);
        const double sinc = x == 0.0 ? 1.0 : std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
        const double phase = 2.0 * std::numbers::pi * n / (numTaps - 1);
        const double window = 0.42 - 0.5 * std::cos(phase) + 0.08 * std::cos(2.0 * phase);
        h[static_cast<std::size_t>(n)] = 2.0 * cutoffCyclesPerSample * sinc * window;
        sum += h[static_cast<std::size_t>(n)];
    }
    for (double& v : h)
        v /= sum;  // unit DC gain
    return h;
}
} // namespace

OctaveFilterBank::OctaveFilterBank(double sampleRate)
    : sampleRate_(sampleRate)
{
    // About 40 Hz resolution (Blackman transition width ~ 110 Hz at 48 kHz).
    numTaps_ = 2 * static_cast<int>(std::lround(sampleRate / 40.0)) + 1;
    const int d = delay();

    std::array<std::vector<double>, kBandCount - 1> lowPass;
    for (std::size_t i = 0; i < lowPass.size(); ++i)
        lowPass[i] = windowedSincLowPass(kBandCenters[i] * std::numbers::sqrt2 / sampleRate, numTaps_);

    for (std::size_t b = 0; b < kBandCount; ++b)
    {
        auto& h = taps_[b];
        h.assign(static_cast<std::size_t>(numTaps_), 0.0);
        for (std::size_t n = 0; n < h.size(); ++n)
        {
            if (b == 0)
                h[n] = lowPass[0][n];
            else if (b < kBandCount - 1)
                h[n] = lowPass[b][n] - lowPass[b - 1][n];
            else
                h[n] = (static_cast<int>(n) == d ? 1.0 : 0.0) - lowPass[b - 1][n];
        }
        double energy = 0.0;
        for (double v : h)
            energy += v * v;
        noiseGain_[b] = std::sqrt(energy);
    }
}

void OctaveFilterBank::transform(std::vector<Complex>& a, bool inverse) const
{
    const std::size_t n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i)
    {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap(a[i], a[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1)
    {
        const std::size_t half = len / 2;
        const std::size_t step = n / len;
        for (std::size_t i = 0; i < n; i += len)
        {
            for (std::size_t k = 0; k < half; ++k)
            {
                const Complex w = inverse ? std::conj(twiddle_[k * step]) : twiddle_[k * step];
                const Complex u = a[i + k];
                const Complex v = a[i + k + half] * w;
                a[i + k] = u + v;
                a[i + k + half] = u - v;
            }
        }
    }
    if (inverse)
    {
        const double scale = 1.0 / static_cast<double>(n);
        for (Complex& v : a)
            v *= scale;
    }
}

void OctaveFilterBank::prepare(std::size_t fftSize)
{
    if (fftSize == fftSize_)
        return;
    fftSize_ = fftSize;
    twiddle_.resize(fftSize / 2);
    for (std::size_t k = 0; k < twiddle_.size(); ++k)
        twiddle_[k] = std::polar(1.0, -2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(fftSize));
    for (std::size_t b = 0; b < kBandCount; ++b)
    {
        spectra_[b].assign(fftSize, Complex {});
        std::copy(taps_[b].begin(), taps_[b].end(), spectra_[b].begin());
        transform(spectra_[b], false);
    }
}

void OctaveFilterBank::apply(int band, std::span<const float> x, std::span<float> y)
{
    const std::size_t len = std::min(x.size(), y.size());
    if (len == 0)
        return;
    std::size_t size = 2;
    while (size < x.size() + static_cast<std::size_t>(numTaps_))
        size <<= 1;
    prepare(size);

    work_.assign(size, Complex {});
    for (std::size_t n = 0; n < x.size(); ++n)
        work_[n] = x[n];
    transform(work_, false);
    const auto& spectrum = spectra_[static_cast<std::size_t>(band)];
    for (std::size_t k = 0; k < size; ++k)
        work_[k] *= spectrum[k];
    transform(work_, true);

    const std::size_t d = static_cast<std::size_t>(delay());
    for (std::size_t n = 0; n < len; ++n)
        y[n] = static_cast<float>(work_[n + d].real());
}
} // namespace nowave
