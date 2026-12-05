// OfflineRenderer (phase-3 P3-09) with a test processor: gain 0.5 on the main input plus the sum of
// the three sidechains, tail 0.25 s, four input buses. Tests the flow (non-realtime before
// prepare, wait for ready), lengths, samples, cancel, batch and the error cases.

#include "offline/OfflineRenderer.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

using namespace nowave::offline;

namespace
{
constexpr double kRate = 48000.0;
constexpr double kTail = 0.25;
constexpr int kInputLength = 3000;  // not a multiple of the block size on purpose

// What a test processor saw. It lives in the fixture, because render() owns the processor and
// destroys it before it returns; reading the processor afterwards would read freed memory.
struct Probe
{
    bool nonRealtimeAtPrepare = false;
    int released = 0;
};

class TestProcessor : public juce::AudioProcessor
{
public:
    explicit TestProcessor(Probe& probeToFill)
        : AudioProcessor(BusesProperties()
                             .withInput("Main", juce::AudioChannelSet::stereo(), true)
                             .withInput("SC1", juce::AudioChannelSet::stereo(), false)
                             .withInput("SC2", juce::AudioChannelSet::stereo(), false)
                             .withInput("SC3", juce::AudioChannelSet::stereo(), false)
                             .withOutput("Out", juce::AudioChannelSet::stereo(), true)),
          probe(probeToFill)
    {
    }

    const juce::String getName() const override { return "Test"; }
    void prepareToPlay(double, int) override { probe.nonRealtimeAtPrepare = isNonRealtime(); }
    void releaseResources() override { ++probe.released; }
    bool isBusesLayoutSupported(const BusesLayout& layout) const override
    {
        const auto out = layout.getMainOutputChannelSet();
        const auto in = layout.getMainInputChannelSet();
        return (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo())
            && (in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo());
    }
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        auto out = getBusBuffer(buffer, false, 0);
        for (int channel = 0; channel < out.getNumChannels(); ++channel)
        {
            auto* data = out.getWritePointer(channel);
            for (int i = 0; i < out.getNumSamples(); ++i)
                data[i] *= 0.5f;
            for (int bus = 1; bus <= 3; ++bus)
            {
                auto sidechain = getBusBuffer(buffer, true, bus);
                if (sidechain.getNumChannels() > channel)
                    for (int i = 0; i < out.getNumSamples(); ++i)
                        data[i] += sidechain.getReadPointer(channel)[i];
            }
        }
    }
    double getTailLengthSeconds() const override { return kTail; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool hasEditor() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}

private:
    Probe& probe;
};

// Folder that disappears with the test.
struct TempFolder
{
    juce::File folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getChildFile("nowave_offline_" + juce::String::toHexString(juce::Random().nextInt64()));
    TempFolder() { folder.createDirectory(); }
    ~TempFolder() { folder.deleteRecursively(); }
    juce::File operator/(const juce::String& name) const { return folder.getChildFile(name); }
    int count() const { return folder.getNumberOfChildFiles(juce::File::findFiles); }
};

float sampleOf(int seed, int channel, int i)
{
    return 0.4f * std::sin(0.01f * static_cast<float>(i) * static_cast<float>(seed) + static_cast<float>(channel));
}

// 32-bit float WAV: written and read back exactly.
juce::File writeInput(const juce::File& file, int seed, int channels, int length = kInputLength, double rate = kRate)
{
    juce::AudioBuffer<float> data(channels, length);
    for (int c = 0; c < channels; ++c)
        for (int i = 0; i < length; ++i)
            data.setSample(c, i, sampleOf(seed, c, i));
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(
        new juce::FileOutputStream(file), rate, static_cast<unsigned int>(channels), 32, {}, 0));
    REQUIRE(writer != nullptr);
    REQUIRE(writer->writeFromAudioSampleBuffer(data, 0, length));
    return file;
}

struct Decoded
{
    bool ok = false;
    juce::AudioBuffer<float> data;
    double sampleRate = 0.0;
    unsigned int bits = 0;
    bool isFloat = false;
};

Decoded readBack(const juce::File& file)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    Decoded result;
    if (reader == nullptr)
        return result;
    result.data.setSize(static_cast<int>(reader->numChannels), static_cast<int>(reader->lengthInSamples));
    result.ok = reader->read(&result.data, 0, static_cast<int>(reader->lengthInSamples), 0, true, true);
    result.sampleRate = reader->sampleRate;
    result.bits = reader->bitsPerSample;
    result.isFloat = reader->usesFloatingPointData;
    return result;
}

struct Fixture
{
    TempFolder temp;
    std::atomic<bool> cancel { false };
    int waits = 0;
    bool waitResult = true;
    Probe last;  // what the processor created last saw

    OfflineRenderer makeRenderer()
    {
        return OfflineRenderer(
            [this] {
                last = Probe {};
                return std::unique_ptr<juce::AudioProcessor>(std::make_unique<TestProcessor>(last));
            },
            [this](juce::AudioProcessor&, std::chrono::milliseconds, const std::atomic<bool>&) {
                ++waits;
                return waitResult;
            });
    }
};

constexpr int kTailSamples = static_cast<int>(kTail * kRate);
}  // namespace

TEST_CASE("Offline render: length is input plus tail and samples are 0.5 x main plus sidechains", "[offline]")
{
    Fixture f;
    OfflineJob job;
    job.mainInput = writeInput(f.temp / "main.wav", 1, 2);
    job.sidechains[0] = writeInput(f.temp / "sc1.wav", 2, 2);
    job.sidechains[1] = writeInput(f.temp / "sc2.wav", 3, 1, 1000);  // mono, shorter
    job.output = f.temp / "out.wav";

    auto renderer = f.makeRenderer();
    std::vector<double> progress;
    const auto result = renderer.render(job, [&](double p) { progress.push_back(p); }, f.cancel);

    REQUIRE(result.ok);
    CHECK(result.error.isEmpty());
    CHECK(result.samplesWritten == kInputLength + kTailSamples);
    CHECK(result.tailUsed == kTail);
    CHECK(f.waits == 1);
    CHECK(f.last.nonRealtimeAtPrepare);
    CHECK(f.last.released == 1);
    REQUIRE_FALSE(progress.empty());
    CHECK(progress.back() == 1.0);
    CHECK(std::is_sorted(progress.begin(), progress.end()));

    const auto out = readBack(job.output);
    REQUIRE(out.ok);
    CHECK(out.bits == 24);
    CHECK_FALSE(out.isFloat);
    CHECK(out.sampleRate == kRate);
    REQUIRE(out.data.getNumChannels() == 2);
    REQUIRE(out.data.getNumSamples() == kInputLength + kTailSamples);
    double worst = 0.0;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < out.data.getNumSamples(); ++i)
        {
            double expected = 0.0;
            if (i < kInputLength)
                expected = 0.5 * sampleOf(1, c, i) + sampleOf(2, c, i);
            if (i < 1000 && c == 0)
                expected += sampleOf(3, 0, i);
            worst = std::max(worst, std::abs(static_cast<double>(out.data.getSample(c, i)) - expected));
        }
    CHECK(worst < 2.0e-7);  // 24-bit quantisation
}

TEST_CASE("Offline render: fixed tail replaces the automatic one", "[offline]")
{
    Fixture f;
    OfflineJob job;
    job.mainInput = writeInput(f.temp / "main.wav", 1, 2);
    job.output = f.temp / "out.wav";
    job.tailSeconds = 0.5;

    auto renderer = f.makeRenderer();
    const auto result = renderer.render(job, {}, f.cancel);
    REQUIRE(result.ok);
    CHECK(result.tailUsed == 0.5);
    CHECK(result.samplesWritten == kInputLength + 24000);
    CHECK(readBack(job.output).data.getNumSamples() == kInputLength + 24000);

    job.output = f.temp / "none.wav";
    job.tailSeconds = 0.0;
    const auto none = renderer.render(job, {}, f.cancel);
    REQUIRE(none.ok);
    CHECK(none.samplesWritten == kInputLength);
}

TEST_CASE("Offline render: mono input gives mono output; sidechains stay off", "[offline]")
{
    Fixture f;
    OfflineJob job;
    job.mainInput = writeInput(f.temp / "main.wav", 4, 1);
    job.output = f.temp / "out.wav";
    auto renderer = f.makeRenderer();
    REQUIRE(renderer.render(job, {}, f.cancel).ok);
    const auto out = readBack(job.output);
    REQUIRE(out.ok);
    REQUIRE(out.data.getNumChannels() == 1);
    CHECK(std::abs(out.data.getSample(0, 100) - 0.5f * sampleOf(4, 0, 100)) < 2.0e-7f);
}

TEST_CASE("Offline render: output formats", "[offline]")
{
    Fixture f;
    OfflineJob job;
    job.mainInput = writeInput(f.temp / "main.wav", 1, 2);
    job.tailSeconds = 0.0;
    auto renderer = f.makeRenderer();

    job.output = f.temp / "float.wav";
    job.format = OutputFormat::Wav32f;
    REQUIRE(renderer.render(job, {}, f.cancel).ok);
    const auto wav = readBack(job.output);
    CHECK(wav.bits == 32);
    CHECK(wav.isFloat);
    CHECK(wav.data.getSample(1, 777) == 0.5f * sampleOf(1, 1, 777));

    job.output = f.temp / "out.aiff";
    job.format = OutputFormat::Aiff24;
    REQUIRE(renderer.render(job, {}, f.cancel).ok);
    const auto aiff = readBack(job.output);
    REQUIRE(aiff.ok);
    CHECK(aiff.bits == 24);
    CHECK(aiff.data.getNumSamples() == kInputLength);
    CHECK(std::abs(aiff.data.getSample(0, 500) - 0.5f * sampleOf(1, 0, 500)) < 2.0e-7f);
}

TEST_CASE("Offline render: cancel leaves no output file", "[offline]")
{
    Fixture f;
    OfflineJob job;
    job.mainInput = writeInput(f.temp / "main.wav", 1, 2);
    job.output = f.temp / "out.wav";
    const int filesBefore = f.temp.count();

    auto renderer = f.makeRenderer();
    const auto result = renderer.render(job, [&](double) { f.cancel = true; }, f.cancel);
    CHECK_FALSE(result.ok);
    CHECK(result.error == "Cancelled");
    CHECK_FALSE(job.output.exists());
    CHECK(f.temp.count() == filesBefore);  // no temporary file either
    CHECK(f.last.released == 1);
}

TEST_CASE("Offline render: batch of three files gives three outputs", "[offline]")
{
    Fixture f;
    std::vector<OfflineJob> jobs(3);
    for (int i = 0; i < 3; ++i)
    {
        jobs[static_cast<std::size_t>(i)].mainInput = writeInput(f.temp / ("in" + juce::String(i) + ".wav"), i + 1, 2);
        jobs[static_cast<std::size_t>(i)].output = f.temp / ("out" + juce::String(i) + ".wav");
    }
    auto renderer = f.makeRenderer();
    std::vector<double> progress;
    const auto results = renderer.renderBatch(jobs, [&](double p) { progress.push_back(p); }, f.cancel);
    REQUIRE(results.size() == 3);
    for (std::size_t i = 0; i < 3; ++i)
    {
        CHECK(results[i].ok);
        CHECK(jobs[i].output.existsAsFile());
    }
    CHECK(f.waits == 3);
    CHECK(progress.back() == 1.0);
    CHECK(std::is_sorted(progress.begin(), progress.end()));
}

TEST_CASE("Offline render: a failing job does not stop the batch; cancel marks the rest", "[offline]")
{
    Fixture f;
    std::vector<OfflineJob> jobs(3);
    jobs[0].mainInput = f.temp / "missing.wav";
    jobs[0].output = f.temp / "o0.wav";
    for (std::size_t i = 1; i < 3; ++i)
    {
        jobs[i].mainInput = writeInput(f.temp / ("in" + juce::String(static_cast<int>(i)) + ".wav"), 1, 2);
        jobs[i].output = f.temp / ("o" + juce::String(static_cast<int>(i)) + ".wav");
    }
    auto renderer = f.makeRenderer();
    auto results = renderer.renderBatch(jobs, {}, f.cancel);
    CHECK_FALSE(results[0].ok);
    CHECK(results[1].ok);
    CHECK(results[2].ok);

    f.cancel = true;
    results = renderer.renderBatch(jobs, {}, f.cancel);
    for (const auto& r : results)
        CHECK(r.error == "Cancelled");
}

TEST_CASE("Offline render: errors are short messages and leave no output", "[offline]")
{
    Fixture f;
    auto renderer = f.makeRenderer();
    OfflineJob job;
    job.mainInput = writeInput(f.temp / "main.wav", 1, 2);
    job.output = f.temp / "out.wav";

    SECTION("sample rate mismatch")
    {
        job.sidechains[0] = writeInput(f.temp / "sc.wav", 2, 2, kInputLength, 44100.0);
        const auto result = renderer.render(job, {}, f.cancel);
        CHECK_FALSE(result.ok);
        CHECK(result.error.contains("sample rate"));
        CHECK_FALSE(result.error.contains(f.temp.folder.getFullPathName()));  // file name only, no path
    }
    SECTION("too many channels")
    {
        job.mainInput = writeInput(f.temp / "three.wav", 1, 3);
        CHECK(renderer.render(job, {}, f.cancel).error.contains("unsupported format"));
    }
    SECTION("sample rate outside the engine range")
    {
        job.mainInput = writeInput(f.temp / "low.wav", 1, 2, kInputLength, 22050.0);
        CHECK(renderer.render(job, {}, f.cancel).error.contains("sample rate"));
    }
    SECTION("missing and unreadable inputs")
    {
        job.mainInput = f.temp / "nope.wav";
        CHECK(renderer.render(job, {}, f.cancel).error.contains("not found"));
        (f.temp / "text.wav").replaceWithText("not audio");
        job.mainInput = f.temp / "text.wav";
        CHECK(renderer.render(job, {}, f.cancel).error.contains("not a readable"));
    }
    SECTION("processor never gets ready")
    {
        f.waitResult = false;
        CHECK(renderer.render(job, {}, f.cancel).error.contains("not ready"));
        CHECK(f.last.released == 1);
    }
    SECTION("output is also an input")
    {
        job.output = job.mainInput;
        job.overwrite = true;
        CHECK_FALSE(renderer.render(job, {}, f.cancel).ok);
    }
    CHECK_FALSE((f.temp / "out.wav").exists());
}

TEST_CASE("Offline render: an existing output is kept without overwrite", "[offline]")
{
    Fixture f;
    auto renderer = f.makeRenderer();
    OfflineJob job;
    job.mainInput = writeInput(f.temp / "main.wav", 1, 2);
    job.output = f.temp / "out.wav";
    job.output.replaceWithText("keep me");

    const auto refused = renderer.render(job, {}, f.cancel);
    CHECK_FALSE(refused.ok);
    CHECK(refused.error.contains("already exists"));
    CHECK(job.output.loadFileAsString() == "keep me");

    job.overwrite = true;
    CHECK(renderer.render(job, {}, f.cancel).ok);
    CHECK(readBack(job.output).data.getNumSamples() == kInputLength + kTailSamples);
}
