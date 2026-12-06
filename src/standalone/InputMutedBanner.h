// Banner "Audio input is muted." of the standalone (phase-5 plan 3.1, F12a part C; stub from P5-01,
// P5-13 implements): shown above the editor while StandaloneHost::isInputMuted() (the input starts
// muted as feedback protection), in the warning colour, with an "Unmute" button; the menu tick of
// "Mute Audio Input" stays in sync.
//
// The host outlives the banner. Threads: message thread only.
//
// Stub (P5-01): an empty component that draws nothing.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace nowave::standalone
{
class StandaloneHost;

class InputMutedBanner : public juce::Component
{
public:
    explicit InputMutedBanner(StandaloneHost& host);
    ~InputMutedBanner() override;

private:
    [[maybe_unused]] StandaloneHost& host; // used from P5-13 on

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(InputMutedBanner)
};
} // namespace nowave::standalone
