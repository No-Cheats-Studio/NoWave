#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace nowave
{
/**
 * Narrow toolbar above the 3D viewport (phase-4 plan 3.3, assumption 4; P4-07 implements, P4-09
 * styles): edit mode, the furnishing switch (not automatable, Q21) and "Reset". It only reports the
 * user's actions through callbacks; the editor turns them into RoomEdits for the processor.
 *
 * Threads: message thread only.
 *
 * Stub since P4-01: an empty component that is not shown anywhere yet.
 */
class ViewportToolbar final : public juce::Component
{
public:
    ViewportToolbar();
    ~ViewportToolbar() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ViewportToolbar)
};
} // namespace nowave
