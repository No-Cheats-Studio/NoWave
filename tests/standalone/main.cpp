// Test runner for the standalone tests: JUCE needs its message manager and GUI subsystem
// initialised before an AudioProcessor, a component or a device manager can be created.

#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_session.hpp>

int main(int argc, char* argv[])
{
    const juce::ScopedJuceInitialiser_GUI juceInitialiser;
    return Catch::Session().run(argc, argv);
}
