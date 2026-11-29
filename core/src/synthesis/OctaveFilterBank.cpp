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

// Overlap-add with a short FFT (phase-1 P09, review R1-W2): blocks of V = N - T + 1 input samples
// give N output samples each, so nothing wraps around. Two consecutive blocks share one complex
// FFT (real and imaginary part): the taps are real, so the real part of the result is the first
// block filtered and the imaginary part the second. The FFT size depends on the taps, not on the
// signal length, so the work stays in the cache and the memory is a few MB even for 10 s at 192 kHz.
void OctaveFilterBank::apply(int band, std::span<const float> x, std::span<float> y)
{
    const std::size_t len = std::min(x.size(), y.size());
    if (len == 0)
        return;
    const std::size_t taps = static_cast<std::size_t>(numTaps_);
    const std::size_t want = taps - 1 + std::min(x.size(), 4 * taps);
    std::size_t size = 2;
    while (size < want)
        size <<= 1;
    prepare(size);

    const std::size_t valid = size - taps + 1; // input samples per block
    const std::size_t blocks = (x.size() + valid - 1) / valid;
    const std::size_t d = static_cast<std::size_t>(delay());
    const auto& spectrum = spectra_[static_cast<std::size_t>(band)];
    std::fill(y.begin(), y.begin() + static_cast<std::ptrdiff_t>(len), 0.0f);
    work_.resize(size);

    // Adds the N outputs of the block starting at input sample `first` (from re or im) to y.
    const auto accumulate = [&](std::size_t first, bool imaginary)
    {
        // Output sample m = first + i of the full convolution is y[m - d].
        const std::size_t iBegin = first >= d ? 0 : d - first;
        const std::size_t end = first + size; // one past the last m of this block
        const std::size_t iEnd = std::min(size, end > d + len ? size - (end - (d + len)) : size);
        for (std::size_t i = iBegin; i < iEnd; ++i)
        {
            const double v = imaginary ? work_[i].imag() : work_[i].real();
            float& out = y[first + i - d];
            out = static_cast<float>(static_cast<double>(out) + v);
        }
    };

    for (std::size_t j = 0; j < blocks; j += 2)
    {
        const std::size_t first0 = j * valid;
        const std::size_t first1 = (j + 1) * valid;
        std::fill(work_.begin(), work_.end(), Complex {});
        const std::size_t count0 = std::min(valid, x.size() - first0);
        for (std::size_t i = 0; i < count0; ++i)
            work_[i].real(x[first0 + i]);
        const bool second = j + 1 < blocks;
        if (second)
        {
            const std::size_t count1 = std::min(valid, x.size() - first1);
            for (std::size_t i = 0; i < count1; ++i)
                work_[i].imag(x[first1 + i]);
        }
        transform(work_, false);
        for (std::size_t k = 0; k < size; ++k)
            work_[k] *= spectrum[k];
        transform(work_, true);

        if (first0 < d + len)
            accumulate(first0, false);
        if (second && first1 < d + len)
            accumulate(first1, true);
    }
}
} // namespace nowave
