// Routing side panel of the standalone (phase-5 plan 3.1, Q22/Q31; stub from P5-01, P5-13
// implements): the routing matrix of StandaloneHost (device inputs to the bus channels, processor
// outputs to device outputs) together with the level meters, registered in the editor's dock
// through addExternalPanel (P5-08a). P5-13 moves the internal RoutingComponent of
// StandaloneWindow.cpp here (reuse) and drops the "Routing..." tool window.
//
// The host outlives the panel. Threads: message thread only.
//
// Stub (P5-01): an empty component that draws nothing.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace nowave::standalone
{
class StandaloneHost;

class RoutingPanel : public juce::Component
{
public:
    explicit RoutingPanel(StandaloneHost& host);
    ~RoutingPanel() override;

private:
    [[maybe_unused]] StandaloneHost& host; // used from P5-13 on

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RoutingPanel)
};
} // namespace nowave::standalone
