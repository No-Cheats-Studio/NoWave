// LookAndFeel of the No Cheats design system (phase-5 plan 3.1; stub from P5-01, P5-05
// implements): colours from the tokens (ui/Palette.h), fonts from ui/Typography.h, own drawing of
// buttons, sliders (1:1 with the pointer, no springs), combo boxes, popup menus, tooltips, scroll
// bars, text editors and the focus ring.
//
// Use: in the plugin only on the editor (setLookAndFeel on the editor, the children inherit it,
// setLookAndFeel(nullptr) before the editor goes); never LookAndFeel::setDefaultLookAndFeel in the
// plugin, it is global per DLL (plan section 5). The standalone app may set it as the default
// (P5-13). The object must outlive every component that uses it.
//
// Threads: message thread only.
//
// Stub (P5-01): a plain LookAndFeel_V4 without overrides.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace nowave
{
class NoCheatsLookAndFeel : public juce::LookAndFeel_V4
{
public:
    NoCheatsLookAndFeel();
    ~NoCheatsLookAndFeel() override;

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoCheatsLookAndFeel)
};
} // namespace nowave
