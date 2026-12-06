// Routing side panel of the standalone (phase-5 plan 3.1, Q22/Q31, P5-13): the routing matrix of
// StandaloneHost (device inputs to the 8 bus channels, the 2 processor outputs to the device outputs)
// and the level meters (device in, the sources, device out), in the editor's dock (the window registers
// it through NoWaveAudioProcessorEditor::addExternalPanel under kPanelId). It replaces the "Routing..."
// and "Meters..." tool windows of P3-13.
//
// Matrix: one row per active device channel, one 30 px cross point per column (a tick in a box, so the
// state is not only a colour); the input columns are grouped Main | SC1 | SC2 | SC3 with L and R below.
// Without an open device the panel says so and offers "Audio Settings...". The panel scrolls
// vertically; the meters run only while it is shown.
//
// The host outlives the panel. onRoutingChanged runs after every cross point the user changes (the window
// stores the settings); onAudioSettings opens the audio settings. Threads: message thread only.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

namespace nowave::standalone
{
class StandaloneHost;

class RoutingPanel final : public juce::Component, private juce::ChangeListener
{
public:
    /** Id under which the panel is registered in the dock. */
    static constexpr const char* kPanelId = "routing";
    /** Title of the panel (dock rail and header). */
    static constexpr const char* kPanelTitle = "Routing";

    explicit RoutingPanel(StandaloneHost& host, std::function<void()> onRoutingChanged = {},
                          std::function<void()> onAudioSettings = {});
    ~RoutingPanel() override;

    /** Icon of the dock rail (24 x 24 grid of ui/IconButton.h): two lines crossing at points. */
    static juce::Path icon();

    /** The meters component (for tests: it is the only component that paints levels). */
    juce::Component& getMeters() noexcept;

    void resized() override;

private:
    class Content;

    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void rebuild();
    int columnWidth() const;

    StandaloneHost& host;
    std::function<void()> routingChanged;
    std::function<void()> audioSettings;
    juce::Viewport viewport;
    std::unique_ptr<Content> content;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RoutingPanel)
};
} // namespace nowave::standalone
