// Six complementary, linear-phase octave band filters whose sum is a pure delay (a Dirac).
// Private to the synthesis module (and its white-box tests).
#pragma once

#include <nowave/types.h>

#include <array>
#include <complex>
#include <cstddef>
#include <span>
#include <vector>

namespace nowave
{
/**
 * Band b < 5 is a low-pass difference of windowed-sinc filters with cut-offs at the geometric
 * midpoints of the band centres (177 Hz ... 2828 Hz); band 0 is the low-pass below 177 Hz, band 5
 * is "Dirac minus low-pass at 2828 Hz". All bands share one odd length, so their sum is exactly
 * a Dirac at delay(). apply() compensates that delay. It filters by overlap-add with an FFT size
 * that depends on the number of taps (not on the signal length).
 * Not thread-safe: apply() caches FFT data for the last FFT size.
 */
class OctaveFilterBank
{
public:
    explicit OctaveFilterBank(double sampleRate);

    double sampleRate() const noexcept { return sampleRate_; }
    int numTaps() const noexcept { return numTaps_; }
    int delay() const noexcept { return (numTaps_ - 1) / 2; }
    const std::vector<double>& taps(int band) const { return taps_[static_cast<std::size_t>(band)]; }
    /** sqrt(sum h^2): amplitude gain for unit-variance white noise. */
    double noiseGain(int band) const { return noiseGain_[static_cast<std::size_t>(band)]; }

    /** y[n] = (x * h_band)[n + delay()] for n < min(x.size(), y.size()); x is zero outside. */
    void apply(int band, std::span<const float> x, std::span<float> y);

private:
    using Complex = std::complex<double>;
    void prepare(std::size_t fftSize);
    void transform(std::vector<Complex>& a, bool inverse) const;

    double sampleRate_;
    int numTaps_ = 0;
    std::array<std::vector<double>, kBandCount> taps_;
    std::array<double, kBandCount> noiseGain_ {};

    std::size_t fftSize_ = 0;
    std::vector<Complex> twiddle_;
    std::array<std::vector<Complex>, kBandCount> spectra_;
    std::vector<Complex> work_;
};
} // namespace nowave
