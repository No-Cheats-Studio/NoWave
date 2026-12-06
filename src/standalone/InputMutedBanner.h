// Banner "Audio input is muted." of the standalone (phase-5 plan 3.1, F12a part C, P5-13): a strip
// above the editor, shown while StandaloneHost::isInputMuted() (the input starts muted as feedback
// protection). Warning colour (--warning: stripe, text), a primary "Unmute" button on the right and
// the explanation in its tooltip. The tick of the menu item "Mute Audio Input" reads the same flag, so
// it stays in sync; onMuteChanged lets the window store the settings and refresh the menu.
//
// The banner hides itself once the input is no longer muted and shows itself again when it is muted
// again: refresh() syncs it with the host (called after every change the window makes, and by a slow
// timer for changes made elsewhere); onVisibilityChanged tells the window to make room or take it back.
//
// The host outlives the banner. Threads: message thread only.
#pragma once

#include "ui/TextLine.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace nowave::standalone
{
class StandaloneHost;

class InputMutedBanner final : public juce::Component, private juce::Timer
{
public:
    /** Height of the banner while it is shown (--space-8). */
    static constexpr int kHeight = 32;

    explicit InputMutedBanner(StandaloneHost& host);
    ~InputMutedBanner() override;

    /** Shows or hides the banner to match host.isInputMuted(); onVisibilityChanged if that changed it. */
    void refresh();

    /** The "Unmute" button (for tests). */
    juce::TextButton& getUnmuteButton() noexcept { return unmuteButton; }
    /** The message line (for tests). */
    const nowave::TextLine& getMessage() const noexcept { return message; }

    /** After "Unmute" has switched the input on (the window stores the settings, refreshes the menu). */
    std::function<void()> onMuteChanged;
    /** After the banner was shown or hidden by refresh(). */
    std::function<void()> onVisibilityChanged;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void timerCallback() override { refresh(); }

    StandaloneHost& host;
    nowave::TextLine message;
    juce::TextButton unmuteButton { "Unmute" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(InputMutedBanner)
};
} // namespace nowave::standalone
