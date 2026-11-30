// LevelMeter: peak and RMS per channel for the standalone's meters (device in, device out and each
// source, P3-Q6). Pure (no JUCE).
//
// Threads: one writer (the audio thread: process()) and one reader (the UI timer: update(),
// level()). The audio thread only folds each block into atomics (peak as a maximum, the sum of
// squares together with its sample count in one 64-bit word), without lock or allocation. The UI
// timer takes what arrived since its last call and lets the shown levels fall by kDecayDbPerSecond.

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>

namespace nowave::standalone
{
class LevelMeter
{
public:
    /** Channels a meter can have (the device channels the routing can address). */
    static constexpr int kMaxChannels = 64;
    /** Shown peak and RMS fall this fast after the signal drops (UI timer). */
    static constexpr float kDecayDbPerSecond = 20.0f;

    /** Message thread. `numChannels` is clamped to 1..kMaxChannels; the only allocation. */
    explicit LevelMeter(int numChannels);

    LevelMeter(const LevelMeter&) = delete;
    LevelMeter& operator=(const LevelMeter&) = delete;

    int numChannels() const noexcept { return channelCount; }

    // --- Audio thread (the only writer) ----------------------------------------------------
    /**
     * Adds a block. Channels beyond numChannels() are ignored, a nullptr channel counts as
     * silence. No allocation, no lock.
     */
    void process(const float* const* channels, int numChannels, int numSamples) noexcept;

    // --- UI thread (the only reader) -------------------------------------------------------
    struct Level
    {
        float peak = 0.0f; ///< linear, shown peak (falls at kDecayDbPerSecond)
        float rms = 0.0f;  ///< linear, shown RMS (falls at kDecayDbPerSecond)
    };

    /**
     * Takes the blocks since the last call: a level above the shown one shows at once, otherwise
     * the shown one falls by kDecayDbPerSecond * elapsedSeconds (but not below the new level).
     */
    void update(double elapsedSeconds) noexcept;
    /** Shown level of a channel after the last update(); zero for channels out of range. */
    Level level(int channel) const noexcept;
    /** Clears the shown levels and what has not been taken yet. */
    void reset() noexcept;

private:
    struct Channel
    {
        std::atomic<float> peak { 0.0f };
        std::atomic<std::uint64_t> energy { 0 }; // sum of squares (float bits, high word) and samples (low word)
        Level shown;                             // UI thread only
    };

    int channelCount;
    std::unique_ptr<Channel[]> channels;
};
} // namespace nowave::standalone
