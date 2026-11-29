#include "audio/ChannelEQ.h"

#include <algorithm>
#include <cmath>

namespace nowave
{
namespace
{
constexpr double kTwoPi = 6.283185307179586476925;

// Gain factor of juce::Decibels::decibelsToGain (minus infinity below -100 dB).
double gainFactor(double gainDb) noexcept
{
    return gainDb > -100.0 ? std::pow(10.0, gainDb * 0.05) : 0.0;
}

ChannelEQ::Coefficients normalised(double b0, double b1, double b2, double a0, double a1, double a2) noexcept
{
    const double inv = 1.0 / a0;
    return { b0 * inv, b1 * inv, b2 * inv, a1 * inv, a2 * inv };
}

// Below Nyquist with a small margin, so a high shelf at 8 kHz stays valid at every rate.
double omegaOf(double sampleRate, double frequency) noexcept
{
    const double limited = std::clamp(frequency, 2.0, 0.49 * sampleRate);
    return kTwoPi * limited / sampleRate;
}
} // namespace

ChannelEQ::Coefficients ChannelEQ::lowShelf(double sampleRate, double frequency, double q, double gainDb) noexcept
{
    const double A = std::sqrt(gainFactor(gainDb));
    const double aminus1 = A - 1.0;
    const double aplus1 = A + 1.0;
    const double omega = omegaOf(sampleRate, frequency);
    const double coso = std::cos(omega);
    const double beta = std::sin(omega) * std::sqrt(A) / q;
    const double aminus1TimesCoso = aminus1 * coso;
    return normalised(A * (aplus1 - aminus1TimesCoso + beta), A * 2.0 * (aminus1 - aplus1 * coso),
                      A * (aplus1 - aminus1TimesCoso - beta), aplus1 + aminus1TimesCoso + beta,
                      -2.0 * (aminus1 + aplus1 * coso), aplus1 + aminus1TimesCoso - beta);
}

ChannelEQ::Coefficients ChannelEQ::highShelf(double sampleRate, double frequency, double q, double gainDb) noexcept
{
    const double A = std::sqrt(gainFactor(gainDb));
    const double aminus1 = A - 1.0;
    const double aplus1 = A + 1.0;
    const double omega = omegaOf(sampleRate, frequency);
    const double coso = std::cos(omega);
    const double beta = std::sin(omega) * std::sqrt(A) / q;
    const double aminus1TimesCoso = aminus1 * coso;
    return normalised(A * (aplus1 + aminus1TimesCoso + beta), A * -2.0 * (aminus1 + aplus1 * coso),
                      A * (aplus1 + aminus1TimesCoso - beta), aplus1 - aminus1TimesCoso + beta,
                      2.0 * (aminus1 - aplus1 * coso), aplus1 - aminus1TimesCoso - beta);
}

ChannelEQ::Coefficients ChannelEQ::peak(double sampleRate, double frequency, double q, double gainDb) noexcept
{
    const double A = std::sqrt(gainFactor(gainDb));
    if (A <= 0.0)
        return {}; // a peak cannot cut to minus infinity; the parameter range never asks for it
    const double omega = omegaOf(sampleRate, frequency);
    const double alpha = 0.5 * std::sin(omega) / q;
    const double c2 = -2.0 * std::cos(omega);
    const double alphaTimesA = alpha * A;
    const double alphaOverA = alpha / A;
    return normalised(1.0 + alphaTimesA, c2, 1.0 - alphaTimesA, 1.0 + alphaOverA, c2, 1.0 - alphaOverA);
}

void ChannelEQ::prepare(double newSampleRate) noexcept
{
    if (newSampleRate > 0.0 && std::isfinite(newSampleRate))
        sampleRate = newSampleRate;
    current = Settings {};
    updateCoefficients();
    reset();
}

void ChannelEQ::reset() noexcept
{
    for (auto& channel : state)
        for (auto& band : channel)
            band = State {};
}

void ChannelEQ::setSettings(const Settings& settings) noexcept
{
    if (settings == current)
        return;
    current = settings;
    updateCoefficients();
}

void ChannelEQ::updateCoefficients() noexcept
{
    bands[0] = lowShelf(sampleRate, kLowShelfHz, kShelfQ, current.lowGainDb);
    bands[1] = peak(sampleRate, current.midFreqHz, kMidQ, current.midGainDb);
    bands[2] = highShelf(sampleRate, kHighShelfHz, kShelfQ, current.highGainDb);
}

void ChannelEQ::process(float* const* channels, int numChannels, int numSamples) noexcept
{
    const int used = std::min(numChannels, kMaxChannels);
    for (int ch = 0; ch < used; ++ch)
    {
        float* data = channels[ch];
        for (int b = 0; b < kBands; ++b)
        {
            const Coefficients& c = bands[b];
            double s1 = state[ch][b].s1;
            double s2 = state[ch][b].s2;
            for (int i = 0; i < numSamples; ++i)
            {
                const double x = data[i];
                const double y = c.b0 * x + s1;
                s1 = c.b1 * x - c.a1 * y + s2;
                s2 = c.b2 * x - c.a2 * y;
                data[i] = static_cast<float>(y);
            }
            // NaN or Inf in the input must not stick; tiny values must not turn denormal.
            if (!std::isfinite(s1) || !std::isfinite(s2))
                s1 = s2 = 0.0;
            if (std::abs(s1) < 1.0e-30)
                s1 = 0.0;
            if (std::abs(s2) < 1.0e-30)
                s2 = 0.0;
            state[ch][b].s1 = s1;
            state[ch][b].s2 = s2;
        }
    }
}
} // namespace nowave
