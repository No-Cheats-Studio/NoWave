#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace nowave::offline
{
enum class OutputFormat
{
    Wav24,   ///< WAV, 24 bit integer
    Wav32f,  ///< WAV, 32 bit float
    Aiff24   ///< AIFF, 24 bit integer
};

/** One render: input files in, one output file out. An unset sidechain file means "bus off". */
struct OfflineJob
{
    juce::File mainInput;                    ///< WAV/AIFF, 1 or 2 channels
    std::array<juce::File, 3> sidechains;    ///< optional WAV/AIFF, 1 or 2 channels each
    juce::File output;
    OutputFormat format = OutputFormat::Wav24;
    std::optional<double> tailSeconds;       ///< unset = "auto": processor.getTailLengthSeconds()
    bool overwrite = false;
};

struct OfflineResult
{
    bool ok = false;
    juce::String error;                      ///< short message for the user, empty when ok
    std::int64_t samplesWritten = 0;         ///< per channel
    double tailUsed = 0.0;                   ///< seconds
};

/**
 * Renders audio files through a juce::AudioProcessor in non-realtime mode (standalone and CLI).
 * Generic: the processor comes from a factory (a fresh instance per job), the wait for a
 * ready processor (NoWave: the room simulation) from an adapter.
 *
 * Flow per job: create the processor, setNonRealtime(true), bus layout from the channel counts of
 * the files, prepareToPlay, waitReady, blocks up to the end of the main input plus the tail,
 * releaseResources. The output goes to a temporary file beside the target and replaces it only on
 * success; on error or cancel nothing is left behind. The length is that of the main input;
 * shorter sidechains are padded with silence.
 */
class OfflineRenderer
{
public:
    static constexpr int kBlockSize = 512;
    static constexpr double kMaxInputHours = 4.0;
    static constexpr auto kReadyTimeout = std::chrono::seconds(60);

    using ProcessorFactory = std::function<std::unique_ptr<juce::AudioProcessor>()>;
    /** Returns true when the processor is ready to render; false on timeout or when `cancel` is set. */
    using WaitReady = std::function<bool(juce::AudioProcessor&, std::chrono::milliseconds, const std::atomic<bool>& cancel)>;
    /** Fraction 0..1 of the job (render) or of the whole batch (renderBatch). */
    using Progress = std::function<void(double)>;

    /** Short reason (no paths) why the processor has no usable room, empty when it has none to report. */
    using RoomProblem = std::function<juce::String(juce::AudioProcessor&)>;

    /** `roomProblem` (optional) is asked right after the processor is created; a reason ends the job at
     *  once (a file problem, not a late room) instead of waiting for a room that never comes. */
    OfflineRenderer(ProcessorFactory factory, WaitReady waitReady, RoomProblem roomProblem = nullptr);

    /** The formats the renderer reads: WAV and AIFF only, on every OS (P3-Q7). */
    static void registerFormats(juce::AudioFormatManager& manager);

    OfflineResult render(const OfflineJob& job, const Progress& progress, const std::atomic<bool>& cancel);

    /** One result per job; after a cancel the remaining jobs report "Cancelled". */
    std::vector<OfflineResult> renderBatch(std::span<const OfflineJob> jobs, const Progress& progress,
                                           const std::atomic<bool>& cancel);

private:
    OfflineResult renderUnchecked(const OfflineJob& job, const Progress& progress, const std::atomic<bool>& cancel);

    ProcessorFactory factory_;
    WaitReady waitReady_;
    RoomProblem roomProblem_;
    juce::AudioFormatManager formats_;
};
}  // namespace nowave::offline
