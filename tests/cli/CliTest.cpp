// nowave-cli as a child process (P3-10): command line, exit codes and the golden-file test (Q27).
// Also checks the audio formats of the shared code the CLI reads with (P3-Q7: WAV and AIFF only).
//
// Golden test (A-5, two stages): the CLI renders a deterministic input with the studio preset on
// the CPU tracer; the result is compared with tests/cli/golden/*.wav.
//   strict (Windows MSVC x64 only): maximum difference <= strictMaxDiffOfPeak x peak;
//   tolerant (all platforms): same length, direct sound +-1 sample, octave band energy +-0.5 dB,
//   T30 +-5 %.
// New goldens only with NOWAVE_UPDATE_GOLDEN=1 (every golden diff goes to review).

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <numbers>
#include <string>
#include <vector>

#include "offline/OfflineRenderer.h"
#include "support/Schroeder.h"

namespace
{
struct CliRun
{
    bool started = false;
    bool finished = false;
    juce::uint32 exitCode = 0;
    juce::String output;  // stdout and stderr
};

CliRun runCli(const juce::StringArray& args, int timeoutMs = 10000)
{
    juce::StringArray command { NOWAVE_TEST_CLI_PATH };
    command.addArray(args);

    CliRun run;
    juce::ChildProcess process;
    run.started = process.start(command);
    if (!run.started)
        return run;
    run.output = process.readAllProcessOutput();
    run.finished = process.waitForProcessToFinish(timeoutMs);
    run.exitCode = process.getExitCode();
    return run;
}

/** A fresh temporary folder, removed with the object. */
struct TempFolder
{
    juce::File folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("nowave_cli_test", "");
    TempFolder() { folder.createDirectory(); }
    ~TempFolder() { folder.deleteRecursively(); }
    juce::File operator/(const juce::String& name) const { return folder.getChildFile(name); }
};

// --- Signals ----------------------------------------------------------------------------------

constexpr double kRate = 48000.0;

/** Deterministic noise: a 32-bit linear congruential generator, exact on every platform. */
class Noise
{
public:
    explicit Noise(std::uint32_t seed) : state(seed) {}
    float next()
    {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<std::int32_t>(state)) / 2147483648.0f;
    }

private:
    std::uint32_t state;
};

/** Click at sample 100, then a noise burst of `burstSeconds` starting at `burstStart` (5 ms fades). */
std::vector<float> makeInput(std::uint32_t seed, std::int64_t clickAt, std::int64_t burstStart, double burstSeconds)
{
    const auto burst = static_cast<std::int64_t>(burstSeconds * kRate);
    std::vector<float> data(static_cast<std::size_t>(burstStart + burst), 0.0f);
    if (clickAt >= 0)
        data[static_cast<std::size_t>(clickAt)] = 0.8f;
    Noise noise(seed);
    const int fade = 240;
    for (std::int64_t i = 0; i < burst; ++i)
    {
        const auto edge = static_cast<float>(std::min<std::int64_t>({ i, burst - 1 - i, fade })) / static_cast<float>(fade);
        data[static_cast<std::size_t>(burstStart + i)] = 0.25f * edge * noise.next();
    }
    return data;
}

bool writeMono(const juce::File& file, const std::vector<float>& data, double rate, int bits = 32)
{
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(
        new juce::FileOutputStream(file), rate, 1u, bits, {}, 0));
    if (writer == nullptr)
        return false;
    const float* channel = data.data();
    return writer->writeFromFloatArrays(&channel, 1, static_cast<int>(data.size()));
}

struct Audio
{
    bool ok = false;
    std::vector<float> data;  // channel 0
    double rate = 0.0;
    int channels = 0;
};

Audio readAudio(const juce::File& file)
{
    juce::AudioFormatManager formats;
    nowave::offline::OfflineRenderer::registerFormats(formats);
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    Audio audio;
    if (reader == nullptr)
        return audio;
    juce::AudioBuffer<float> buffer(static_cast<int>(reader->numChannels), static_cast<int>(reader->lengthInSamples));
    if (!reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, true))
        return audio;
    audio.data.assign(buffer.getReadPointer(0), buffer.getReadPointer(0) + buffer.getNumSamples());
    audio.rate = reader->sampleRate;
    audio.channels = static_cast<int>(reader->numChannels);
    audio.ok = true;
    return audio;
}

// --- Measurements -----------------------------------------------------------------------------

constexpr int kNumBands = 7;  // octave bands 125 Hz .. 8 kHz
constexpr double kBandCenters[kNumBands] = { 125, 250, 500, 1000, 2000, 4000, 8000 };

void fft(std::vector<std::complex<double>>& x)
{
    const auto n = x.size();
    for (std::size_t i = 1, j = 0; i < n; ++i)
    {
        auto bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap(x[i], x[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1)
    {
        const auto step = std::polar(1.0, -2.0 * std::numbers::pi / static_cast<double>(len));
        for (std::size_t i = 0; i < n; i += len)
        {
            std::complex<double> w = 1.0;
            for (std::size_t k = 0; k < len / 2; ++k, w *= step)
            {
                const auto a = x[i + k];
                const auto b = x[i + k + len / 2] * w;
                x[i + k] = a + b;
                x[i + k + len / 2] = a - b;
            }
        }
    }
}

std::vector<double> bandEnergiesDb(const std::vector<float>& signal, double rate)
{
    std::size_t n = 1;
    while (n < signal.size())
        n <<= 1;
    std::vector<std::complex<double>> spectrum(n);
    for (std::size_t i = 0; i < signal.size(); ++i)
        spectrum[i] = signal[i];
    fft(spectrum);

    std::vector<double> bands;
    for (const double centre : kBandCenters)
    {
        const auto lo = static_cast<std::size_t>(std::ceil(centre / std::numbers::sqrt2 * static_cast<double>(n) / rate));
        const auto hi = static_cast<std::size_t>(std::ceil(centre * std::numbers::sqrt2 * static_cast<double>(n) / rate));
        double energy = 0.0;
        for (auto bin = lo; bin < hi && bin < n / 2; ++bin)
            energy += std::norm(spectrum[bin]);
        bands.push_back(10.0 * std::log10(energy + 1e-30));
    }
    return bands;
}

float peakOf(const std::vector<float>& signal)
{
    float peak = 0.0f;
    for (const float v : signal)
        peak = std::max(peak, std::abs(v));
    return peak;
}

/** First sample above 1e-3 of the peak: the direct sound of the click. */
std::int64_t directSoundSample(const std::vector<float>& signal)
{
    const float threshold = 1e-3f * peakOf(signal);
    for (std::size_t i = 0; i < signal.size(); ++i)
        if (std::abs(signal[i]) > threshold)
            return static_cast<std::int64_t>(i);
    return -1;
}

// --- Golden comparison ------------------------------------------------------------------------

struct Tolerances
{
    double strictMaxDiffOfPeak = 1e-5;
    double bandDb = 0.5;
    double t30Relative = 0.05;
    int directSamples = 1;
};

struct Verdict
{
    bool strict = false;    ///< stage 1: the signal as such
    bool tolerant = false;  ///< stage 2: length, direct sound, band energies, T30
    juce::String why;
};

Verdict compare(const std::vector<float>& actual, const std::vector<float>& golden, double rate, const Tolerances& tol)
{
    Verdict verdict;
    if (actual.size() != golden.size() || golden.empty())
    {
        verdict.why = "length " + juce::String(static_cast<juce::int64>(actual.size())) + " instead of "
                      + juce::String(static_cast<juce::int64>(golden.size()));
        return verdict;
    }

    double maxDiff = 0.0;
    for (std::size_t i = 0; i < actual.size(); ++i)
        maxDiff = std::max(maxDiff, std::abs(static_cast<double>(actual[i]) - static_cast<double>(golden[i])));
    verdict.strict = maxDiff <= tol.strictMaxDiffOfPeak * static_cast<double>(peakOf(golden));
    if (!verdict.strict)
        verdict.why += "max diff " + juce::String(maxDiff / static_cast<double>(peakOf(golden)), 8) + " of peak; ";

    verdict.tolerant = true;
    const auto directDiff = std::llabs(directSoundSample(actual) - directSoundSample(golden));
    if (directDiff > tol.directSamples)
    {
        verdict.tolerant = false;
        verdict.why += "direct sound " + juce::String(static_cast<juce::int64>(directDiff)) + " samples off; ";
    }
    const auto bandsActual = bandEnergiesDb(actual, rate);
    const auto bandsGolden = bandEnergiesDb(golden, rate);
    for (int b = 0; b < kNumBands; ++b)
    {
        const auto diff = std::abs(bandsActual[static_cast<std::size_t>(b)] - bandsGolden[static_cast<std::size_t>(b)]);
        if (diff > tol.bandDb)
        {
            verdict.tolerant = false;
            verdict.why += "band " + juce::String(kBandCenters[b], 0) + " Hz " + juce::String(diff, 3) + " dB off; ";
        }
    }
    const auto t30Actual = nowave::test::measureRt60(actual, rate, -5.0, -35.0);
    const auto t30Golden = nowave::test::measureRt60(golden, rate, -5.0, -35.0);
    if (t30Golden <= 0.0 || t30Actual <= 0.0 || std::abs(t30Actual - t30Golden) > tol.t30Relative * t30Golden)
    {
        verdict.tolerant = false;
        verdict.why += "T30 " + juce::String(t30Actual, 4) + " s instead of " + juce::String(t30Golden, 4) + " s; ";
    }
    return verdict;
}

std::vector<float> scaledByDb(const std::vector<float>& signal, double db)
{
    const auto gain = static_cast<float>(std::pow(10.0, db / 20.0));
    std::vector<float> scaled(signal);
    for (auto& v : scaled)
        v *= gain;
    return scaled;
}

// --- Golden files -----------------------------------------------------------------------------

juce::File goldenDir() { return juce::File(NOWAVE_TEST_GOLDEN_DIR); }

bool updateGolden()
{
    return juce::SystemStats::getEnvironmentVariable("NOWAVE_UPDATE_GOLDEN", {}) == "1";
}

constexpr bool strictStageApplies =
#if JUCE_WINDOWS && defined(_MSC_VER) && defined(_M_X64)
    true;
#else
    false;
#endif

juce::String platformName()
{
#if JUCE_WINDOWS
    return "windows";
#elif JUCE_MAC
    return "macos";
#else
    return "linux";
#endif
}

juce::String compilerName()
{
#if defined(_MSC_VER) && !defined(__clang__)
    return "MSVC " + juce::String(_MSC_VER);
#elif defined(__clang__)
    return "clang " + juce::String(__clang_major__) + "." + juce::String(__clang_minor__);
#elif defined(__GNUC__)
    return "gcc " + juce::String(__GNUC__) + "." + juce::String(__GNUC_MINOR__);
#else
    return "unknown";
#endif
}

Tolerances readTolerances()
{
    Tolerances tol;
    const auto json = juce::JSON::parse(goldenDir().getChildFile("golden.json"));
    if (const auto* object = json.getDynamicObject())
    {
        const auto number = [&](const char* name, double fallback) {
            const auto value = object->getProperty(name);
            return value.isVoid() ? fallback : static_cast<double>(value);
        };
        tol.strictMaxDiffOfPeak = number("strictMaxDiffOfPeak", tol.strictMaxDiffOfPeak);
        tol.bandDb = number("bandToleranceDb", tol.bandDb);
        tol.t30Relative = number("t30ToleranceRelative", tol.t30Relative);
        tol.directSamples = static_cast<int>(number("directSoundToleranceSamples", tol.directSamples));
    }
    return tol;
}

juce::String goldenPlatform()
{
    const auto json = juce::JSON::parse(goldenDir().getChildFile("golden.json"));
    return json.getProperty("platform", {}).toString();
}

void writeGoldenJson(const Tolerances& tol)
{
    auto* object = new juce::DynamicObject();
    juce::var root(object);
    object->setProperty("description", "Golden files of the CLI test (tests/cli/CliTest.cpp). Created with NOWAVE_UPDATE_GOLDEN=1.");
    object->setProperty("platform", platformName() + (strictStageApplies ? "-msvc-x64" : ""));
    object->setProperty("compiler", compilerName());
    object->setProperty("version", juce::String(NOWAVE_TEST_PROJECT_VERSION));
    object->setProperty("command", "render --preset studio --device cpu --tail 1.0 --format wav32f");
    object->setProperty("sampleRate", kRate);
    object->setProperty("strictMaxDiffOfPeak", tol.strictMaxDiffOfPeak);
    object->setProperty("bandToleranceDb", tol.bandDb);
    object->setProperty("t30ToleranceRelative", tol.t30Relative);
    object->setProperty("directSoundToleranceSamples", tol.directSamples);
    object->setProperty("bandsHz", juce::var(juce::Array<juce::var> { 125, 250, 500, 1000, 2000, 4000, 8000 }));
    goldenDir().getChildFile("golden.json").replaceWithText(juce::JSON::toString(root));
}

struct GoldenCase
{
    const char* name;
    bool withSidechain;
    const char* file;
};
constexpr GoldenCase kGoldenCases[] = { { "main only", false, "studio_main.wav" },
                                        { "main with a sidechain", true, "studio_main_sc1.wav" } };

/** Renders one golden case with the real CLI and returns the exit code and the output file. */
CliRun renderGoldenCase(const TempFolder& temp, const GoldenCase& golden, juce::File& output)
{
    const auto main = temp / "main.wav";
    const auto sidechain = temp / "sc1.wav";
    REQUIRE(writeMono(main, makeInput(1, 100, 4800, 0.5), kRate));
    REQUIRE(writeMono(sidechain, makeInput(2, -1, 2400, 0.3), kRate));
    output = temp / golden.file;

    juce::StringArray args { "render", "--in", main.getFullPathName() };
    if (golden.withSidechain)
        args.addArray({ "--sc1", sidechain.getFullPathName() });
    args.addArray({ "--out", output.getFullPathName(), "--preset", "studio", "--device", "cpu",
                    "--tail", "1.0", "--format", "wav32f" });
    return runCli(args, 300000);
}
}  // namespace

// --- Command line -----------------------------------------------------------------------------

TEST_CASE("nowave-cli --version prints the project version and exits with 0", "[cli]")
{
    const auto run = runCli({ "--version" });
    REQUIRE(run.started);
    REQUIRE(run.finished);
    CHECK(run.exitCode == 0);
    CHECK(run.output.trim() == juce::String(NOWAVE_TEST_PROJECT_VERSION));
}

TEST_CASE("nowave-cli without arguments or with an unknown one exits with 1 (usage)", "[cli]")
{
    for (const auto& args : { juce::StringArray {}, juce::StringArray { "--no-such-option" },
                              juce::StringArray { "render" },
                              juce::StringArray { "render", "--in", "a.wav" },
                              juce::StringArray { "render", "--in", "a.wav", "--out", "b.wav", "--bogus", "x" },
                              juce::StringArray { "render", "--in", "a.wav", "--out", "b.wav", "--tail", "soon" },
                              juce::StringArray { "render", "--in", "a.wav", "--out", "b.wav", "--format", "mp3" },
                              juce::StringArray { "render", "--in", "a.wav", "--out", "b.wav", "--preset", "nowhere" },
                              juce::StringArray { "render", "--in", "a.wav", "--out", "b.wav", "--device", "tpu" },
                              juce::StringArray { "render", "--in", "a.wav", "--out", "b.wav", "--state", "s", "--preset", "studio" },
                              juce::StringArray { "render", "--in", "a.wav", "--out", "b.wav", "--scene", "s.json", "--preset", "studio" },
                              juce::StringArray { "render", "--in", "a.wav", "--out", "b.wav", "--state", "s", "--scene", "s.json" },
                              juce::StringArray { "batch", "--in", "a.wav", "x/a.wav", "--out-dir", "o" },
                              juce::StringArray { "list-presets", "extra" } })
    {
        CAPTURE(args.joinIntoString(" "));
        const auto run = runCli(args);
        REQUIRE(run.started);
        REQUIRE(run.finished);
        CHECK(run.exitCode == 1);
    }
}

TEST_CASE("nowave-cli --help prints the usage and exits with 0", "[cli]")
{
    const auto run = runCli({ "--help" });
    REQUIRE(run.finished);
    CHECK(run.exitCode == 0);
    CHECK(run.output.contains("nowave-cli render"));
    CHECK(run.output.contains("--scene <scene.json>"));
}

TEST_CASE("nowave-cli list-presets lists the six presets and the old keys", "[cli]")
{
    const auto run = runCli({ "list-presets" });
    REQUIRE(run.finished);
    CHECK(run.exitCode == 0);
    for (const char* key : { "studio", "concert_hall", "glass_atrium", "living_room", "parking_garage", "classroom",
                             "small_room", "cathedral" })
    {
        CAPTURE(key);
        CHECK(run.output.contains(juce::String(key) + "\t"));
    }
    CHECK(juce::StringArray::fromLines(run.output.trim()).size() == 8);
}

TEST_CASE("nowave-cli list-devices lists at least the CPU", "[cli]")
{
    const auto run = runCli({ "list-devices" }, 60000);
    REQUIRE(run.finished);
    CHECK(run.exitCode == 0);
    CHECK(run.output.contains("cpu\t"));
}

TEST_CASE("nowave-cli reports file problems with exit 2 and never overwrites without --overwrite", "[cli]")
{
    TempFolder temp;
    const auto input = temp / "in.wav";
    REQUIRE(writeMono(input, makeInput(1, 100, 480, 0.01), kRate));
    const auto other = temp / "other_rate.wav";
    REQUIRE(writeMono(other, makeInput(1, 100, 480, 0.01), 44100.0));
    const auto existing = temp / "existing.wav";
    REQUIRE(existing.replaceWithText("do not touch"));

    SECTION("existing output without --overwrite")
    {
        const auto run = runCli({ "render", "--in", input.getFullPathName(), "--out", existing.getFullPathName() });
        REQUIRE(run.finished);
        CHECK(run.exitCode == 2);
        CHECK(existing.loadFileAsString() == "do not touch");
    }
    SECTION("missing input")
    {
        const auto run = runCli({ "render", "--in", (temp / "nope.wav").getFullPathName(), "--out", (temp / "o.wav").getFullPathName() });
        REQUIRE(run.finished);
        CHECK(run.exitCode == 2);
        CHECK_FALSE((temp / "o.wav").exists());
    }
    SECTION("sidechain with another sample rate")
    {
        const auto run = runCli({ "render", "--in", input.getFullPathName(), "--sc1", other.getFullPathName(),
                                  "--out", (temp / "o.wav").getFullPathName() });
        REQUIRE(run.finished);
        CHECK(run.exitCode == 2);
        CHECK_FALSE((temp / "o.wav").exists());
    }
    SECTION("a state file that is no NoWave state")
    {
        const auto state = temp / "state.bin";
        REQUIRE(state.replaceWithText("not a state"));
        const auto run = runCli({ "render", "--in", input.getFullPathName(), "--out", (temp / "o.wav").getFullPathName(),
                                  "--state", state.getFullPathName() });
        REQUIRE(run.finished);
        CHECK(run.exitCode == 2);
    }
    SECTION("batch: every missing file is reported, exit 2")
    {
        const auto run = runCli({ "batch", "--in", (temp / "a.wav").getFullPathName(), (temp / "b.wav").getFullPathName(),
                                  "--out-dir", (temp / "out").getFullPathName() });
        REQUIRE(run.finished);
        CHECK(run.exitCode == 2);
        CHECK(run.output.contains("a.wav"));
        CHECK(run.output.contains("b.wav"));
    }
}

TEST_CASE("nowave-cli batch renders every input into the output folder; --overwrite replaces", "[cli]")
{
    TempFolder temp;
    const auto first = temp / "one.wav";
    const auto second = temp / "two.wav";
    REQUIRE(writeMono(first, makeInput(1, 100, 480, 0.02), kRate));
    REQUIRE(writeMono(second, makeInput(3, 100, 480, 0.04), kRate));
    const auto outDir = temp / "out";
    const auto outOne = outDir.getChildFile("one.aiff");

    juce::StringArray args { "batch", "--in", first.getFullPathName(), second.getFullPathName(),
                             "--out-dir", outDir.getFullPathName(), "--preset", "studio", "--device", "cpu",
                             "--tail", "0.25", "--format", "aiff24" };
    const auto run = runCli(args, 120000);
    INFO(run.output);
    REQUIRE(run.finished);
    CHECK(run.exitCode == 0);
    const auto one = readAudio(outOne);
    const auto two = readAudio(outDir.getChildFile("two.aiff"));
    REQUIRE(one.ok);
    REQUIRE(two.ok);
    CHECK(one.data.size() == 480 + 960 + 12000);   // input (480 + 20 ms) plus 0.25 s tail
    CHECK(two.data.size() == 480 + 1920 + 12000);

    // Same call again: the outputs exist, nothing is replaced (exit 2) ...
    const auto before = outOne.getLastModificationTime();
    CHECK(runCli(args, 120000).exitCode == 2);
    CHECK(outOne.getLastModificationTime() == before);
    // ... with --overwrite it is.
    args.add("--overwrite");
    CHECK(runCli(args, 120000).exitCode == 0);
}

TEST_CASE("nowave-cli stops with exit 3 when the timeout is over", "[cli]")
{
    TempFolder temp;
    const auto input = temp / "in.wav";
    REQUIRE(writeMono(input, makeInput(1, 100, 480, 0.01), kRate));
    const auto run = runCli({ "render", "--in", input.getFullPathName(), "--out", (temp / "o.wav").getFullPathName(),
                              "--preset", "studio", "--device", "cpu", "--tail", "0.1", "--timeout", "0.001" },
                            120000);
    REQUIRE(run.finished);
    CHECK(run.exitCode == 3);
    CHECK_FALSE((temp / "o.wav").exists());
}

// --- State and scene files (P3-11) --------------------------------------------------------------

namespace
{
/** The JUCE XML envelope of a plugin state: magic, little-endian text length, UTF-8 text, NUL. */
juce::MemoryBlock stateBlob(const std::string& xml)
{
    juce::MemoryOutputStream out;
    out.writeInt(0x21324356);
    out.writeInt(static_cast<int>(xml.size()));
    out.write(xml.data(), xml.size());
    out.writeByte(0);
    return out.getMemoryBlock();
}

/** A format-1 state as NoWave 1.0 writes it: the studio preset on the CPU with dry/wet `dryWet`. */
std::string stateXml(const std::string& dryWet)
{
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?> <NOWAVE_STATE stateFormat=\"1\" nowaveVersion=\"1.0.0\" "
           "gpuDevice=\"cpu\"><PARAM id=\"dry_wet\" value=\"" + dryWet + "\"/><ROOM type=\"preset\" id=\"studio\"/>"
           "</NOWAVE_STATE>";
}

double energyFrom(const std::vector<float>& data, std::size_t from)
{
    double sum = 0.0;
    for (std::size_t i = from; i < data.size(); ++i)
        sum += static_cast<double>(data[i]) * static_cast<double>(data[i]);
    return sum;
}

// A small concrete room without furniture (builds in milliseconds).
constexpr const char* kSceneJson = R"({
  "format": "nowave-scene",
  "version": 1,
  "name": "CLI test room",
  "description": "5 x 4 x 2.6 m, concrete, no furniture",
  "room": {
    "width": 5.0, "length": 4.0, "height": 2.6,
    "floorPlan": { "type": "regular", "walls": 4, "rotationDegrees": 0.0 },
    "patchSize": 1.0, "seed": 3,
    "walls": [ { "material": "concrete_rough", "fill": true } ],
    "floor": [ { "material": "concrete_floor", "fill": true } ],
    "ceiling": [ { "material": "concrete_rough", "fill": true } ]
  },
  "furnishing": { "enabled": false, "style": "garage", "density": 0.0, "seed": 1, "keepClear": [] },
  "furniture": { "overrides": [], "added": [] },
  "materials": []
})";

// Input 480 + 960 samples (20 ms burst), tail 0.25 s; the tail is measured from 100 ms after the input.
constexpr std::size_t kInputSamples = 480 + 960;
constexpr std::size_t kTailFrom = kInputSamples + 4800;
}  // namespace

TEST_CASE("nowave-cli --state with a valid format-1 state renders with its room and parameters", "[cli]")
{
    TempFolder temp;
    const auto input = temp / "in.wav";
    REQUIRE(writeMono(input, makeInput(1, 100, 480, 0.02), kRate));
    auto renderWith = [&temp, &input](const std::string& dryWet)
    {
        const auto state = temp / juce::String("state_" + dryWet + ".bin");
        const auto blob = stateBlob(stateXml(dryWet));
        REQUIRE(state.replaceWithData(blob.getData(), blob.getSize()));
        const auto out = temp / juce::String("out_" + dryWet + ".wav");
        const auto run = runCli({ "render", "--in", input.getFullPathName(), "--out", out.getFullPathName(), "--state",
                                  state.getFullPathName(), "--device", "cpu", "--tail", "0.25" },
                                120000);
        INFO(run.output);
        REQUIRE(run.finished);
        CHECK(run.exitCode == 0);
        return readAudio(out);
    };

    const auto wet = renderWith("100.0");
    const auto dry = renderWith("0.0");
    REQUIRE(wet.ok);
    REQUIRE(dry.ok);
    CHECK(wet.data.size() == kInputSamples + 12000);
    CHECK(dry.data.size() == wet.data.size());
    // The room of the state rings in the tail; the state's dry/wet of 0 % silences it.
    const double wetTail = energyFrom(wet.data, kTailFrom);
    CHECK(wetTail > 1e-6);
    CHECK(energyFrom(dry.data, kTailFrom) < 1e-4 * wetTail);
}

TEST_CASE("nowave-cli rejects a hostile state file with exit 2 instead of crashing", "[cli]")
{
    TempFolder temp;
    const auto input = temp / "in.wav";
    REQUIRE(writeMono(input, makeInput(1, 100, 480, 0.01), kRate));
    // Two million nested elements: JUCE's recursive XML parser would overflow the stack.
    std::string xml = "<NOWAVE_STATE stateFormat=\"1\">";
    xml.reserve(xml.size() + 6000000);
    for (int i = 0; i < 2000000; ++i)
        xml += "<a>";
    const auto blob = stateBlob(xml);
    const auto state = temp / "hostile.bin";
    REQUIRE(state.replaceWithData(blob.getData(), blob.getSize()));

    const auto run = runCli({ "render", "--in", input.getFullPathName(), "--out", (temp / "o.wav").getFullPathName(),
                              "--state", state.getFullPathName(), "--device", "cpu" },
                            60000);
    INFO(run.output);
    REQUIRE(run.finished);
    CHECK(run.exitCode == 2);
    CHECK(run.output.contains("not a NoWave state"));
    CHECK_FALSE((temp / "o.wav").exists());
}

TEST_CASE("nowave-cli names a refused room of the state (exit 2, no path), it does not wait for a late room", "[cli]")
{
    TempFolder temp;
    const auto input = temp / "in.wav";
    REQUIRE(writeMono(input, makeInput(1, 100, 480, 0.01), kRate));

    const auto renderWithRoom = [&](const std::string& roomXml, const juce::String& name)
    {
        const auto xml = "<NOWAVE_STATE stateFormat=\"1\" nowaveVersion=\"1.0.0\" gpuDevice=\"cpu\">" + roomXml + "</NOWAVE_STATE>";
        const auto blob = stateBlob(xml);
        const auto state = temp / name;
        REQUIRE(state.replaceWithData(blob.getData(), blob.getSize()));
        const auto start = juce::Time::getMillisecondCounter();
        auto run = runCli({ "render", "--in", input.getFullPathName(), "--out", (temp / "o.wav").getFullPathName(),
                            "--state", state.getFullPathName(), "--device", "cpu", "--tail", "0.1" },
                          120000);
        INFO(run.output);
        REQUIRE(run.finished);
        CHECK(juce::Time::getMillisecondCounter() - start < 20000);  // far below the 60 s ready timeout
        CHECK_FALSE((temp / "o.wav").exists());
        return run;
    };

    SECTION("a network (UNC) path")
    {
        const auto run = renderWithRoom("<ROOM type=\"file\" id=\"\\\\192.0.2.1\\share\\room.obj\"/>", "unc.bin");
        CHECK(run.exitCode == 2);
        CHECK(run.output.contains("room file of the state was refused"));
        CHECK_FALSE(run.output.contains("not ready"));
        CHECK_FALSE(run.output.contains("192.0.2.1"));
    }
    SECTION("a local file that does not exist")
    {
        const auto missing = (temp / "gone.obj").getFullPathName().toStdString();
        const auto run = renderWithRoom("<ROOM type=\"file\" id=\"" + missing + "\"/>", "missing.bin");
        CHECK(run.exitCode == 2);
        CHECK(run.output.contains("room file of the state was refused"));
        CHECK_FALSE(run.output.contains("gone.obj"));
    }
}

TEST_CASE("nowave-cli --scene renders a scene file; a broken scene is a file problem (exit 2)", "[cli]")
{
    TempFolder temp;
    const auto input = temp / "in.wav";
    REQUIRE(writeMono(input, makeInput(1, 100, 480, 0.02), kRate));
    const auto scene = temp / "room.json";
    const auto out = temp / "o.wav";
    auto renderScene = [&]
    {
        return runCli({ "render", "--in", input.getFullPathName(), "--out", out.getFullPathName(), "--scene",
                        scene.getFullPathName(), "--device", "cpu", "--tail", "0.25" },
                      120000);
    };

    SECTION("a valid scene")
    {
        REQUIRE(scene.replaceWithText(kSceneJson));
        const auto run = renderScene();
        INFO(run.output);
        REQUIRE(run.finished);
        CHECK(run.exitCode == 0);
        const auto audio = readAudio(out);
        REQUIRE(audio.ok);
        CHECK(audio.data.size() == kInputSamples + 12000);
        CHECK(energyFrom(audio.data, kTailFrom) > 1e-6);
    }
    SECTION("not a scene")
    {
        REQUIRE(scene.replaceWithText("{ \"format\": \"nowave-scene\" "));
        const auto run = renderScene();
        REQUIRE(run.finished);
        CHECK(run.exitCode == 2);
        CHECK(run.output.contains("not a valid scene"));
        CHECK_FALSE(out.exists());
    }
    SECTION("a scene that cannot be built")
    {
        REQUIRE(scene.replaceWithText(juce::String(kSceneJson).replace("concrete_floor", "no_such_material")));
        const auto run = renderScene();
        REQUIRE(run.finished);
        CHECK(run.exitCode == 2);
        CHECK(run.output.contains("cannot be built"));
        CHECK_FALSE(out.exists());
    }
    SECTION("a missing scene file")
    {
        const auto run = renderScene();
        REQUIRE(run.finished);
        CHECK(run.exitCode == 2);
        CHECK_FALSE(out.exists());
    }
}

TEST_CASE("nowave-cli reads --state, the room file of the state and --scene from a folder with umlauts",
          "[cli][unicode]")
{
    // P4-02: "Räume_ü" (UTF-8 in the source); the arguments come from the wide command line, the
    // room path of the state is UTF-8 in the state and opened through the wide APIs.
    TempFolder temp;
    const auto folder = temp / juce::String(juce::CharPointer_UTF8("R\xc3\xa4ume_\xc3\xbc"));
    REQUIRE(folder.createDirectory());
    const auto input = folder.getChildFile("in.wav");
    REQUIRE(writeMono(input, makeInput(1, 100, 480, 0.02), kRate));
    const auto out = folder.getChildFile(juce::String(juce::CharPointer_UTF8("aus_\xc3\xa4.wav")));

    SECTION("--state with a file room in the same folder")
    {
        const auto room = folder.getChildFile(juce::String(juce::CharPointer_UTF8("raum_\xc3\xbc.obj")));
        REQUIRE(room.replaceWithText("v -2 0 -2.5\nv 2 0 -2.5\nv 2 0 2.5\nv -2 0 2.5\n"
                                     "v -2 3 -2.5\nv 2 3 -2.5\nv 2 3 2.5\nv -2 3 2.5\n"
                                     "f 1 2 3\nf 1 3 4\nf 5 7 6\nf 5 8 7\nf 1 5 6\nf 1 6 2\n"
                                     "f 2 6 7\nf 2 7 3\nf 3 7 8\nf 3 8 4\nf 4 8 5\nf 4 5 1\n"));
        const auto roomPath = room.getFullPathName();
        REQUIRE_FALSE(roomPath.containsAnyOf("&<>\"")); // goes into an XML attribute as it is
        const auto xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?> <NOWAVE_STATE stateFormat=\"1\" nowaveVersion=\"1.0.0\" "
                         "gpuDevice=\"cpu\"><PARAM id=\"dry_wet\" value=\"100.0\"/><ROOM type=\"file\" id=\""
                         + roomPath.toStdString() + "\"/></NOWAVE_STATE>";
        const auto blob = stateBlob(xml);
        const auto state = folder.getChildFile(juce::String(juce::CharPointer_UTF8("zustand_\xc3\xa4.nwstate")));
        REQUIRE(state.replaceWithData(blob.getData(), blob.getSize()));

        const auto run = runCli({ "render", "--in", input.getFullPathName(), "--out", out.getFullPathName(), "--state",
                                  state.getFullPathName(), "--device", "cpu", "--tail", "0.25" },
                                120000);
        INFO(run.output);
        REQUIRE(run.finished);
        CHECK(run.exitCode == 0); // a refused or unreadable room of the state would be exit 2
        const auto audio = readAudio(out);
        REQUIRE(audio.ok);
        CHECK(audio.data.size() == kInputSamples + 12000);
    }
    SECTION("--scene")
    {
        const auto scene = folder.getChildFile(juce::String(juce::CharPointer_UTF8("szene_\xc3\xbc.json")));
        REQUIRE(scene.replaceWithText(kSceneJson));
        const auto run = runCli({ "render", "--in", input.getFullPathName(), "--out", out.getFullPathName(), "--scene",
                                  scene.getFullPathName(), "--device", "cpu", "--tail", "0.25" },
                                120000);
        INFO(run.output);
        REQUIRE(run.finished);
        CHECK(run.exitCode == 0);
        const auto audio = readAudio(out);
        REQUIRE(audio.ok);
        CHECK(energyFrom(audio.data, kTailFrom) > 1e-6);
    }
}

TEST_CASE("The shared code reads and writes only WAV and AIFF (no FLAC, no Ogg Vorbis)", "[cli]")
{
    juce::AudioFormatManager formats;
    nowave::offline::OfflineRenderer::registerFormats(formats);

    CHECK(formats.findFormatForFileExtension("wav") != nullptr);
    CHECK(formats.findFormatForFileExtension("aiff") != nullptr);
    for (int i = 0; i < formats.getNumKnownFormats(); ++i)
    {
        const auto name = formats.getKnownFormat(i)->getFormatName();
        CAPTURE(name);
        CHECK_FALSE(name.containsIgnoreCase("flac"));
        CHECK_FALSE(name.containsIgnoreCase("ogg"));
    }
    CHECK(formats.getNumKnownFormats() == 2);  // on every OS (no CoreAudioFormat, no Windows Media)
}

// --- Golden files -----------------------------------------------------------------------------

TEST_CASE("Golden: the CLI render with the studio preset matches the golden files", "[cli][golden]")
{
    const auto tol = readTolerances();
    for (const auto& golden : kGoldenCases)
    {
        CAPTURE(golden.name);
        TempFolder temp;
        juce::File output;
        const auto run = renderGoldenCase(temp, golden, output);
        INFO(run.output);
        REQUIRE(run.finished);
        REQUIRE(run.exitCode == 0);

        const auto actual = readAudio(output);
        REQUIRE(actual.ok);
        CHECK(actual.rate == kRate);
        CHECK(actual.channels == 1);

        if (updateGolden())
        {
            goldenDir().createDirectory();
            REQUIRE(output.copyFileTo(goldenDir().getChildFile(golden.file)));
            writeGoldenJson(tol);
        }

        const auto reference = readAudio(goldenDir().getChildFile(golden.file));
        REQUIRE(reference.ok);
        const auto verdict = compare(actual.data, reference.data, kRate, tol);
        INFO(verdict.why);
        CHECK(verdict.tolerant);
        if (strictStageApplies && goldenPlatform().startsWith("windows"))
            CHECK(verdict.strict);
    }
}

TEST_CASE("Golden counter-probe: a render changed by 0.5 dB fails both stages", "[cli][golden]")
{
    const auto tol = readTolerances();
    for (const auto& golden : kGoldenCases)
    {
        CAPTURE(golden.name);
        const auto reference = readAudio(goldenDir().getChildFile(golden.file));
        REQUIRE(reference.ok);

        // The unchanged copy passes both stages (the comparison itself is sound).
        const auto same = compare(reference.data, reference.data, kRate, tol);
        CHECK(same.strict);
        CHECK(same.tolerant);

        // Stage 1 reacts to 0.5 dB, as the plan says.
        CHECK_FALSE(compare(scaledByDb(reference.data, 0.5), reference.data, kRate, tol).strict);
        // Stage 2 allows +-0.5 dB per band (inclusive, so exactly 0.5 dB sits on the edge): 0.6 dB must fail it.
        CHECK_FALSE(compare(scaledByDb(reference.data, 0.6), reference.data, kRate, tol).tolerant);
        CHECK_FALSE(compare(scaledByDb(reference.data, -0.6), reference.data, kRate, tol).tolerant);

        // A shifted direct sound and a wrong length fail stage 2.
        auto shifted = reference.data;
        shifted.insert(shifted.begin(), 3, 0.0f);
        shifted.resize(reference.data.size());
        CHECK_FALSE(compare(shifted, reference.data, kRate, tol).tolerant);
        auto shorter = reference.data;
        shorter.pop_back();
        CHECK_FALSE(compare(shorter, reference.data, kRate, tol).tolerant);
    }
}

TEST_CASE("Golden: the sidechain case differs clearly from the main-only case", "[cli][golden]")
{
    // Without this a sidechain that never reaches the engine (source off) would go unnoticed.
    const auto mainOnly = readAudio(goldenDir().getChildFile(kGoldenCases[0].file));
    const auto withSidechain = readAudio(goldenDir().getChildFile(kGoldenCases[1].file));
    REQUIRE(mainOnly.ok);
    REQUIRE(withSidechain.ok);
    REQUIRE(mainOnly.data.size() == withSidechain.data.size());
    float maxDiff = 0.0f;
    for (std::size_t i = 0; i < mainOnly.data.size(); ++i)
        maxDiff = std::max(maxDiff, std::abs(mainOnly.data[i] - withSidechain.data[i]));
    CHECK(maxDiff > 0.05f * peakOf(mainOnly.data));
}

TEST_CASE("Golden files are small", "[cli][golden]")
{
    juce::int64 total = 0;
    for (const auto& file : goldenDir().findChildFiles(juce::File::findFiles, false, "*.wav"))
        total += file.getSize();
    CHECK(total > 0);
    CHECK(total <= 2 * 1024 * 1024);
}
