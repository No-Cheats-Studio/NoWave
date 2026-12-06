// Dock of the side panels (phase-5 plan 3.1/3.3; frozen interface from P5-01, P5-08a implements):
// a rail of icon buttons (layout::kRailWidth) and at most one open panel (layout::kPanelWidth) with
// a title. The editor registers Generator and Materials; the standalone adds Routing through the
// editor (addExternalPanel, P5-08a).
//
// The editor places the host on EditorRects::rail united with EditorRects::panel while a panel is
// open (only the rail while closed) and tells it whether the panel overlays the viewport; the host
// lays out rail and panel inside its bounds. Clicking a rail icon opens its panel or closes it if
// it is already open; Esc closes it (P5-08a). Every change of the open panel, by the user or by
// openPanel()/closePanel(), calls onOpenPanelChanged afterwards (the editor runs its layout again).
//
// Ownership: the host owns the panel components; they live until the host is destroyed.
//
// Threads: message thread only. Errors: addPanel() with an empty id, an id already used or a null
// component does nothing and returns false; openPanel() with an unknown id does nothing.
//
// Stub (P5-01): keeps the panels and the open id, draws nothing and lays nothing out.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <vector>

namespace nowave
{
class SidePanelHost : public juce::Component
{
public:
    SidePanelHost();
    ~SidePanelHost() override;

    /** Adds a panel at the end of the rail (closed); false if refused (see the file comment). */
    bool addPanel(juce::String id, juce::String title, juce::Path icon, std::unique_ptr<juce::Component> content);

    int getNumPanels() const noexcept;
    /** Id of the panel at `index` in rail order; empty if out of range. */
    juce::String getPanelId(int index) const;
    /** The panel component with this id; nullptr if unknown. */
    juce::Component* getPanel(const juce::String& id) const noexcept;

    /** Opens the panel with this id (closing another one). */
    void openPanel(const juce::String& id);
    /** Closes the open panel, if any. */
    void closePanel();
    /** Id of the open panel; empty while closed. */
    juce::String getOpenPanelId() const;
    bool isPanelOpen() const noexcept;

    /** Whether the open panel lies over the viewport (EditorRects::panelOverlays). */
    void setOverlayMode(bool overlays);
    bool isOverlayMode() const noexcept;

    /** Called on the message thread after the open panel changed. */
    std::function<void()> onOpenPanelChanged;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    struct Entry
    {
        juce::String id;
        juce::String title;
        juce::Path icon;
        std::unique_ptr<juce::Component> content;
    };

    void setOpenPanel(const juce::String& id);

    std::vector<Entry> panels;
    juce::String openId;
    bool overlayMode = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SidePanelHost)
};
} // namespace nowave
