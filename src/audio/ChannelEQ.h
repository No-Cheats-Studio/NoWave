#pragma once

namespace nowave
{
/**
 * 3-band EQ (low shelf 200 Hz, mid peak, high shelf 8 kHz) for up to two channels.
 *
 * Real-time safe (phase-1 P11): setSettings() and process() run on the audio thread without
 * allocation or locks; the coefficients are computed in place when a setting changes. (The
 * previous juce::dsp::IIR version allocated a new coefficient object for every change.) The
 * formulas are the RBJ cookbook ones of juce::dsp::IIR::Coefficients (makeLowShelf,
 * makePeakFilter, makeHighShelf), the filters run in transposed direct form II with double state.
 */
class ChannelEQ
{
public:
    static constexpr int kMaxChannels = 2;
    static constexpr double kLowShelfHz = 200.0;
    static constexpr double kHighShelfHz = 8000.0;
    static constexpr double kShelfQ = 0.707;
    static constexpr double kMidQ = 1.0;

    struct Settings
    {
        float lowGainDb = 0.0f;
        float midGainDb = 0.0f;
        float midFreqHz = 1000.0f;
        float highGainDb = 0.0f;

        bool operator==(const Settings&) const = default;
    };

    /** Normalised biquad: y = b0 x + b1 x1 + b2 x2 - a1 y1 - a2 y2. */
    struct Coefficients
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    };

    static Coefficients lowShelf(double sampleRate, double frequency, double q, double gainDb) noexcept;
    static Coefficients peak(double sampleRate, double frequency, double q, double gainDb) noexcept;
    static Coefficients highShelf(double sampleRate, double frequency, double q, double gainDb) noexcept;

    /** Not real-time critical, but allocation-free: sets the rate, unity settings, clears the state. */
    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    /** Recomputes the coefficients if `settings` differ from the current ones. */
    void setSettings(const Settings& settings) noexcept;
    const Settings& settings() const noexcept { return current; }
    /** In place on numChannels (1..kMaxChannels; more are left untouched) channels. */
    void process(float* const* channels, int numChannels, int numSamples) noexcept;

private:
    static constexpr int kBands = 3;

    struct State
    {
        double s1 = 0.0, s2 = 0.0;
    };

    void updateCoefficients() noexcept;

    double sampleRate = 48000.0;
    Settings current;
    Coefficients bands[kBands];
    State state[kMaxChannels][kBands];
};
} // namespace nowave
