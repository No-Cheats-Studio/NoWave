#include "offline/OfflineRenderer.h"

#include <nowave/types.h>

#include <algorithm>
#include <cmath>
#include <exception>

namespace nowave::offline
{
namespace
{
constexpr int kMaxMainChannels = 2;
constexpr int kMaxSidechainChannels = 2;

OfflineResult failure(const juce::String& message)
{
    OfflineResult result;
    result.error = message;
    return result;
}

juce::AudioChannelSet channelSetFor(int channels)
{
    return channels == 0 ? juce::AudioChannelSet::disabled()
         : channels == 1 ? juce::AudioChannelSet::mono()
                         : juce::AudioChannelSet::stereo();
}

struct InputFile
{
    std::unique_ptr<juce::AudioFormatReader> reader;
    int channels() const { return reader != nullptr ? static_cast<int>(reader->numChannels) : 0; }
    std::int64_t length() const { return reader != nullptr ? reader->lengthInSamples : 0; }
};

// Calls releaseResources() on every exit path once prepareToPlay() has run.
struct PreparedGuard
{
    juce::AudioProcessor& processor;
    bool prepared = false;
    ~PreparedGuard()
    {
        if (prepared)
            processor.releaseResources();
    }
};

std::unique_ptr<juce::AudioFormatWriter> makeWriter(OutputFormat format, juce::FileOutputStream* stream,
                                                    double sampleRate, unsigned int channels)
{
    const auto set = channelSetFor(static_cast<int>(channels));
    switch (format)
    {
        case OutputFormat::Wav24:
            return std::unique_ptr<juce::AudioFormatWriter>(
                juce::WavAudioFormat().createWriterFor(stream, sampleRate, set, 24, {}, 0));
        case OutputFormat::Wav32f:
            return std::unique_ptr<juce::AudioFormatWriter>(
                juce::WavAudioFormat().createWriterFor(stream, sampleRate, set, 32, {}, 0));
        case OutputFormat::Aiff24:
            return std::unique_ptr<juce::AudioFormatWriter>(
                juce::AiffAudioFormat().createWriterFor(stream, sampleRate, set, 24, {}, 0));
    }
    delete stream;
    return nullptr;
}
}  // namespace

OfflineRenderer::OfflineRenderer(ProcessorFactory factory, WaitReady waitReady, RoomProblem roomProblem)
    : factory_(std::move(factory)), waitReady_(std::move(waitReady)), roomProblem_(std::move(roomProblem))
{
    registerFormats(formats_);
}

void OfflineRenderer::registerFormats(juce::AudioFormatManager& manager)
{
    // Explicitly WAV and AIFF (P3-Q7), not registerBasicFormats(): that adds CoreAudioFormat on macOS.
    manager.registerFormat(new juce::WavAudioFormat(), true);
    manager.registerFormat(new juce::AiffAudioFormat(), false);
}

OfflineResult OfflineRenderer::render(const OfflineJob& job, const Progress& progress, const std::atomic<bool>& cancel)
{
    try
    {
        return renderUnchecked(job, progress, cancel);
    }
    catch (const std::exception&)
    {
        return failure("Rendering failed unexpectedly");
    }
    catch (...)
    {
        return failure("Rendering failed unexpectedly");
    }
}

std::vector<OfflineResult> OfflineRenderer::renderBatch(std::span<const OfflineJob> jobs, const Progress& progress,
                                                        const std::atomic<bool>& cancel)
{
    std::vector<OfflineResult> results;
    results.reserve(jobs.size());
    const double count = static_cast<double>(jobs.size());
    for (std::size_t i = 0; i < jobs.size(); ++i)
    {
        if (cancel.load())
        {
            results.push_back(failure("Cancelled"));
            continue;
        }
        const double base = static_cast<double>(i);
        results.push_back(render(jobs[i],
                                 [&](double fraction) {
                                     if (progress)
                                         progress((base + fraction) / count);
                                 },
                                 cancel));
    }
    if (progress && !jobs.empty())
        progress(1.0);
    return results;
}

OfflineResult OfflineRenderer::renderUnchecked(const OfflineJob& job, const Progress& progress,
                                               const std::atomic<bool>& cancel)
{
    if (cancel.load())
        return failure("Cancelled");

    // --- Output target -----------------------------------------------------------------------
    if (job.output == juce::File())
        return failure("No output file given");
    if (job.output.isDirectory())
        return failure("The output path is a folder");
    if (job.output.exists() && !job.overwrite)
        return failure("The output file already exists: " + job.output.getFileName());

    // --- Inputs ------------------------------------------------------------------------------
    const auto open = [&](const juce::File& file, const char* what, int minChannels, int maxChannels,
                          InputFile& into) -> juce::String {
        if (!file.existsAsFile())
            return juce::String(what) + " not found: " + file.getFileName();
        if (file == job.output)
            return "The output file is also an input file";
        into.reader.reset(formats_.createReaderFor(file));
        if (into.reader == nullptr)
            return juce::String(what) + " is not a readable WAV or AIFF file: " + file.getFileName();
        const int channels = into.channels();
        if (channels < minChannels || channels > maxChannels || into.reader->lengthInSamples <= 0)
            return juce::String(what) + " has an unsupported format (" + juce::String(channels)
                 + " channels, " + juce::String(into.length()) + " samples): " + file.getFileName();
        return {};
    };

    InputFile main;
    if (const auto error = open(job.mainInput, "Main input", 1, kMaxMainChannels, main); error.isNotEmpty())
        return failure(error);

    const double sampleRate = main.reader->sampleRate;
    if (sampleRate < kMinSampleRate || sampleRate > kMaxSampleRate)
        return failure("Unsupported sample rate: " + juce::String(sampleRate, 0) + " Hz");
    if (static_cast<double>(main.length()) > kMaxInputHours * 3600.0 * sampleRate)
        return failure("The input is longer than " + juce::String(static_cast<int>(kMaxInputHours)) + " hours");

    std::array<InputFile, 3> sidechains;
    for (std::size_t i = 0; i < sidechains.size(); ++i)
    {
        if (job.sidechains[i] == juce::File())
            continue;
        const auto what = "Sidechain " + juce::String(static_cast<int>(i) + 1);
        if (const auto error = open(job.sidechains[i], what.toRawUTF8(), 1, kMaxSidechainChannels, sidechains[i]);
            error.isNotEmpty())
            return failure(error);
        if (sidechains[i].reader->sampleRate != sampleRate)
            return failure(what + " has a different sample rate than the main input: " + job.sidechains[i].getFileName());
    }

    // --- Processor and bus layout ------------------------------------------------------------
    auto processor = factory_ ? factory_() : nullptr;
    if (processor == nullptr)
        return failure("The processor could not be created");

    // A refused or unloadable room never becomes ready: report the reason now (a file problem).
    if (roomProblem_)
        if (const auto problem = roomProblem_(*processor); problem.isNotEmpty())
            return failure(problem);

    processor->setNonRealtime(true);

    auto layout = processor->getBusesLayout();
    const int inputBuses = processor->getBusCount(true);
    for (std::size_t i = 0; i < sidechains.size(); ++i)
        if (sidechains[i].channels() > 0 && inputBuses < static_cast<int>(i) + 2)
            return failure("The processor has no input for sidechain " + juce::String(static_cast<int>(i) + 1));
    if (inputBuses < 1 || processor->getBusCount(false) < 1)
        return failure("The processor has no audio bus");

    for (int bus = 0; bus < inputBuses; ++bus)
    {
        const int channels = bus == 0 ? main.channels()
                           : bus <= 3 ? sidechains[static_cast<std::size_t>(bus) - 1].channels()
                                      : 0;
        layout.getChannelSet(true, bus) = channelSetFor(channels);
    }
    layout.getChannelSet(false, 0) = channelSetFor(main.channels());
    if (!processor->checkBusesLayoutSupported(layout))
        layout.getChannelSet(false, 0) = juce::AudioChannelSet::stereo();
    if (!processor->checkBusesLayoutSupported(layout) || !processor->setBusesLayout(layout))
        return failure("The processor does not support this combination of input channels");

    const int outChannels = layout.getChannelSet(false, 0).size();
    const int inTotal = processor->getTotalNumInputChannels();
    const int bufferChannels = std::max({inTotal, processor->getTotalNumOutputChannels(), outChannels, 1});

    processor->setRateAndBufferSizeDetails(sampleRate, kBlockSize);
    PreparedGuard guard { *processor };
    processor->prepareToPlay(sampleRate, kBlockSize);
    guard.prepared = true;

    if (!waitReady_ || !waitReady_(*processor, std::chrono::duration_cast<std::chrono::milliseconds>(kReadyTimeout), cancel))
        return failure(cancel.load() ? "Cancelled" : "The room was not ready in time");

    // --- Tail --------------------------------------------------------------------------------
    double tail = job.tailSeconds ? *job.tailSeconds : processor->getTailLengthSeconds();
    if (!std::isfinite(tail) || tail < 0.0 || tail > kMaxInputHours * 3600.0)
        return failure(job.tailSeconds ? "The tail length is not valid" : "The tail length is unknown, give a fixed tail");
    const auto tailSamples = static_cast<std::int64_t>(std::ceil(tail * sampleRate));
    const std::int64_t total = main.length() + tailSamples;

    // --- Output: temporary file beside the target, renamed on success -----------------------
    const auto folder = job.output.getParentDirectory();
    if (!folder.exists() && !folder.createDirectory())
        return failure("The output folder could not be created");
    juce::TemporaryFile temporary(job.output);
    auto* stream = new juce::FileOutputStream(temporary.getFile());
    if (stream->failedToOpen())
    {
        delete stream;
        return failure("The output file could not be written: " + job.output.getFileName());
    }
    auto writer = makeWriter(job.format, stream, sampleRate, static_cast<unsigned int>(outChannels));
    if (writer == nullptr)
        return failure("The output file could not be written: " + job.output.getFileName());

    // --- Blocks ------------------------------------------------------------------------------
    juce::AudioBuffer<float> buffer(bufferChannels, kBlockSize);
    juce::MidiBuffer midi;
    const auto feed = [&](const InputFile& file, int bus, std::int64_t position, int count) {
        if (file.reader == nullptr)
            return;
        const int first = processor->getChannelIndexInProcessBlockBuffer(true, bus, 0);
        const auto available = static_cast<int>(std::clamp<std::int64_t>(file.length() - position, 0, count));
        if (available > 0)
            file.reader->read(buffer.getArrayOfWritePointers() + first, file.channels(), position, available);
        // Beyond `available` the block stays silent: it was cleared before.
    };

    for (std::int64_t position = 0; position < total; position += kBlockSize)
    {
        if (cancel.load())
            return failure("Cancelled");
        const int count = static_cast<int>(std::min<std::int64_t>(kBlockSize, total - position));
        buffer.clear();
        feed(main, 0, position, count);
        for (std::size_t i = 0; i < sidechains.size(); ++i)
            feed(sidechains[i], static_cast<int>(i) + 1, position, count);

        juce::AudioBuffer<float> block(buffer.getArrayOfWritePointers(), bufferChannels, count);
        midi.clear();
        processor->processBlock(block, midi);

        if (!writer->writeFromFloatArrays(block.getArrayOfReadPointers(), outChannels, count))
            return failure("The output file could not be written (disk full?)");
        if (progress)
            progress(static_cast<double>(position + count) / static_cast<double>(total));
    }

    writer.reset();  // flushes and closes the temporary file
    if (!temporary.overwriteTargetFileWithTemporary())
        return failure("The output file could not be replaced: " + job.output.getFileName());

    OfflineResult result;
    result.ok = true;
    result.samplesWritten = total;
    result.tailUsed = tail;
    return result;
}
}  // namespace nowave::offline
