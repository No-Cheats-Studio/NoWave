// Generator side panel (phase-5 plan P5-09, Q21, label generator). P5-01 registers the file with
// the contract of the stub that the panel keeps: it adds no parameter. P5-09 adds prefill,
// generate, export and the confirmation path.

#include "PluginProcessor.h"
#include "ui/GeneratorPanel.h"
#include "ui/MaterialCatalog.h"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("Generator panel: created on a processor without adding a parameter (Q21)", "[plugin][generator]")
{
    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu());
    const auto parameters = processor.getParameters().size();
    nowave::MaterialCatalog catalog(juce::File::getSpecialLocation(juce::File::tempDirectory)
                                        .getChildFile("nowave_p501_generator_materials")
                                        .getFullPathName()
                                        .toWideCharPointer());
    {
        nowave::GeneratorPanel panel(processor, catalog);
        panel.setSize(340, 600);
        CHECK(processor.getParameters().size() == parameters);
    }
    CHECK(processor.getParameters().size() == parameters);
}
