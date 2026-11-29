// Smoke test of the real plugin processor: prepare, process noise, release.

#include "PluginProcessor.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

TEST_CASE("Plugin processes 200 blocks of stereo noise with finite output", "[plugin]")
{
    constexpr double kSampleRate = 48000.0;
    constexpr int kBlockSize = 512;
    constexpr int kBlocks = 200;

    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu()); // plugin tests force the CPU (phase-1 A13, P06)
    processor.setRateAndBufferSizeDetails(kSampleRate, kBlockSize);
    processor.prepareToPlay(kSampleRate, kBlockSize);
    REQUIRE(processor.getTotalNumInputChannels() == 2);
    REQUIRE(processor.getTotalNumOutputChannels() == 2);

    juce::AudioBuffer<float> buffer(2, kBlockSize);
    juce::MidiBuffer midi;
    juce::Random random(20261129); // fixed seed

    int nonFinite = 0;
    double outputEnergy = 0.0;
    for (int block = 0; block < kBlocks; ++block)
    {
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            for (int i = 0; i < kBlockSize; ++i)
                buffer.setSample(ch, i, random.nextFloat() - 0.5f);

        processor.processBlock(buffer, midi);

        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            for (int i = 0; i < kBlockSize; ++i)
            {
                const float s = buffer.getSample(ch, i);
                if (!std::isfinite(s))
                    ++nonFinite;
                else
                    outputEnergy += static_cast<double>(s) * s;
            }
    }
    processor.releaseResources();

    REQUIRE(nonFinite == 0);
    // Without a room the plugin stays dry, so the output must still carry the input signal.
    REQUIRE(outputEnergy > 0.0);
}
