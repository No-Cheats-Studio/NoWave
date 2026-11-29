// The audio thread of the real plugin (phase-1 P11, Q32): processBlock() neither allocates nor
// frees, counted with operator new/delete (ScopedAllocationCounter) and, on Windows, with the C
// heap functions (ScopedMallocCounter: JUCE and PFFFT allocate with malloc). Covered: the four
// bus layouts mono/stereo in and out, blocks of 1, 64, 512 and 4096 samples (4096 is larger than
// the prepared 512), parameter changes between blocks (EQ, dry/wet, gains), and IR handovers
// while the audio runs (a moved source and a changed output type re-trace the room).
// Before P11 ReverbEngine::processBlock resized its wet buffer (ReverbEngine.cpp:111), the JUCE
// convolution took new IRs on the audio thread and the JUCE EQ allocated new coefficients.

#include "MallocCounter.h"
#include "PluginTestSupport.h"
#include "support/AllocationCounter.h"

#include <catch2/catch_message.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <thread>

using namespace nowave;
using namespace nowave::plugintest;

namespace
{
struct Counts
{
    std::size_t newCalls = 0;
    std::size_t deleteCalls = 0;
    std::size_t mallocCalls = 0;
    std::size_t freeCalls = 0;
    int blocks = 0;

    std::size_t total() const noexcept { return newCalls + deleteCalls + mallocCalls + freeCalls; }
};

// One processBlock() of `numSamples` samples, counted. The buffer view and the input are made
// before counting starts.
void countedBlock(NoWaveAudioProcessor& processor, juce::AudioBuffer<float>& storage, int numSamples,
                  Noise& noise, Counts& counts)
{
    const int inputs = processor.getTotalNumInputChannels();
    for (int ch = 0; ch < storage.getNumChannels(); ++ch)
        for (int i = 0; i < numSamples; ++i)
            storage.setSample(ch, i, ch < inputs ? 0.25f * noise.next() : 0.0f);
    juce::AudioBuffer<float> view(storage.getArrayOfWritePointers(), storage.getNumChannels(), numSamples);
    juce::MidiBuffer midi;
    {
        const test::ScopedAllocationCounter heap;
        const test::ScopedMallocCounter cHeap;
        processor.processBlock(view, midi);
        counts.newCalls += heap.allocations();
        counts.deleteCalls += heap.deallocations();
        counts.mallocCalls += cHeap.allocations();
        counts.freeCalls += cHeap.deallocations();
    }
    ++counts.blocks;
}

// Blocks of `numSamples` for about `seconds`, changing parameters every 8th block.
void runBlocks(NoWaveAudioProcessor& processor, juce::AudioBuffer<float>& storage, int numSamples,
               double seconds, Noise& noise, Counts& counts)
{
    const int blocks = std::max(4, static_cast<int>(seconds * kSampleRate / numSamples));
    for (int b = 0; b < blocks; ++b)
    {
        if (b % 8 == 4)
        {
            const float step = static_cast<float>((b / 8) % 5);
            setParameter(processor, ParamIDs::srcEqLowGain, -6.0f + 3.0f * step);
            setParameter(processor, ParamIDs::srcEqMidFreq, 400.0f + 300.0f * step);
            setParameter(processor, ParamIDs::dstEqHighGain, 6.0f - 3.0f * step);
            setParameter(processor, ParamIDs::dstEqMidGain, 2.0f * step - 4.0f);
            setParameter(processor, ParamIDs::dryWet, 20.0f + 15.0f * step);
            setParameter(processor, ParamIDs::inputGain, -step);
            setParameter(processor, ParamIDs::gain, step - 2.0f);
        }
        countedBlock(processor, storage, numSamples, noise, counts);
    }
}

// A change that re-traces the room, with counted blocks running until the engine has published
// the new IR (paced, so the simulation thread runs meanwhile), then 0.5 s for the crossfade and
// the retirement of the old kernels. Returns false if no new IR came within 30 s.
template <typename Change>
bool handoverWhileRunning(NoWaveAudioProcessor& processor, juce::AudioBuffer<float>& storage, Noise& noise,
                          Counts& counts, Change change)
{
    using namespace std::chrono_literals;
    const auto before = processor.getEngineStatus().syntheses;
    change();
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    while (processor.getEngineStatus().syntheses <= before && std::chrono::steady_clock::now() < deadline)
    {
        countedBlock(processor, storage, kBlockSize, noise, counts);
        std::this_thread::sleep_for(1ms);
    }
    const bool published = processor.getEngineStatus().syntheses > before;
    runBlocks(processor, storage, kBlockSize, 0.5, noise, counts);
    return published;
}
} // namespace

TEST_CASE("processBlock is allocation-free: 4 bus layouts, blocks of 1, 64, 512 and 4096 samples",
          "[plugin]")
{
#if defined(_WIN32)
    REQUIRE(test::mallocCountingAvailable()); // otherwise the C heap would not be checked
#endif
    constexpr std::array<std::array<int, 2>, 4> kLayouts { { { 2, 2 }, { 1, 1 }, { 1, 2 }, { 2, 1 } } };
    constexpr std::array<int, 4> kBlocks { 1, 64, 512, 4096 };
    for (const auto& layout : kLayouts)
    {
        const int inputs = layout[0];
        const int outputs = layout[1];
        INFO("layout " << inputs << " in, " << outputs << " out");
        NoWaveAudioProcessor processor;
        setUpStudio(processor);
        REQUIRE(setLayout(processor, inputs, outputs));
        prepare(processor);
        REQUIRE(waitForResult(processor) == SimulationStatus::Ready);

        juce::AudioBuffer<float> storage(std::max(inputs, outputs), 4096);
        Noise noise(4242u);
        Counts counts;
        // The IR is taken over and faded in on the audio thread.
        runBlocks(processor, storage, kBlockSize, 1.0, noise, counts);
        for (const int block : kBlocks)
            runBlocks(processor, storage, block, block == 1 ? 0.05 : 0.5, noise, counts);

        // IR handovers while the audio runs: a moved source, then two sources (SpeakerBox), then a
        // moved listener with blocks of 4096 samples afterwards.
        CHECK(handoverWhileRunning(processor, storage, noise, counts,
                                   [&] { setParameter(processor, ParamIDs::srcX, -1.0f); }));
        CHECK(handoverWhileRunning(processor, storage, noise, counts, [&]
                                   { setParameter(processor, ParamIDs::outputType,
                                                  static_cast<float>(OutputType::SpeakerBox)); }));
        CHECK(handoverWhileRunning(processor, storage, noise, counts,
                                   [&] { setParameter(processor, ParamIDs::dstX, 1.0f); }));
        runBlocks(processor, storage, 4096, 1.0, noise, counts);
        processor.releaseResources();

        std::printf("layout %d/%d: %d blocks, %llu syntheses, new %zu, delete %zu, malloc %zu, free %zu\n",
                    inputs, outputs, counts.blocks,
                    static_cast<unsigned long long>(processor.getEngineStatus().syntheses), counts.newCalls, counts.deleteCalls, counts.mallocCalls,
                    counts.freeCalls);
        INFO("new " << counts.newCalls << ", delete " << counts.deleteCalls << ", malloc " << counts.mallocCalls
                    << ", free " << counts.freeCalls << " in " << counts.blocks << " blocks");
        CHECK(counts.total() == 0);
    }
}

TEST_CASE("Meta-test: the plugin allocation counters see a vector and a JUCE buffer resize", "[plugin]")
{
#if defined(_WIN32)
    REQUIRE(test::mallocCountingAvailable());
#endif
    juce::AudioBuffer<float> buffer(2, 16);
    std::size_t newCalls = 0;
    std::size_t mallocCalls = 0;
    {
        const test::ScopedAllocationCounter heap;
        const test::ScopedMallocCounter cHeap;
        std::vector<float> leak(64);
        buffer.setSize(2, 4096, false, false, true); // JUCE HeapBlock: malloc, not operator new
        newCalls = heap.allocations();
        mallocCalls = cHeap.allocations();
    }
    CHECK(newCalls >= 1);
#if defined(_WIN32)
    CHECK(mallocCalls >= 2); // the vector (operator new -> malloc) and the JUCE buffer
#else
    CHECK(mallocCalls == 0);
#endif
}
