// Dock of the side panels (phase-5 plan 3.1/3.3; frozen interface from P5-01, implemented in
// P5-08a): a rail of icon buttons (layout::kRailWidth) and at most one open panel
// (layout::kPanelWidth) with a title row and a close button. The editor registers Generator and
// Materials; the standalone adds Routing through the editor (addExternalPanel).
//
// The editor places the host on EditorRects::rail united with EditorRects::panel while a panel is
// open (only the rail while closed); the host lays out rail and panel inside its bounds. The panel
// component gets the area under the title row (no padding: the panel pads its own content) and is
// visible only while open. Clicking a rail icon opens its panel or closes it if it is already open;
// the close button and Esc close it. Every change of the open panel, by the user or by
// openPanel()/closePanel(), calls onOpenPanelChanged afterwards (the editor runs its layout again).
//
// Keyboard: the rail buttons and the panel content are focusable and follow in this order, so Tab
// goes from the rail into the open panel. Esc, pressed anywhere inside the host, closes the panel;
// if the focus was in the panel, it returns to that panel's rail button. The rail buttons are
// toggles (accessibility: button, checked while their panel is open) with the panel title as name
// and tooltip.
//
// The panel never overlays the viewport (decision P5-08a-2, see ui/EditorLayout.h); setOverlayMode()
// only stores the flag for a later overlay.
//
// Ownership: the host owns the panel components; they live until the host is destroyed.
//
// Threads: message thread only. Errors: addPanel() with an empty id, an id already used or a null
// component does nothing and returns false; openPanel() with an unknown id does nothing.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <vector>

namespace nowave
{
class IconButton;
class TextLine;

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
    /** The rail button of the panel with this id (its component id is the panel id); nullptr if unknown. */
    juce::Button* getRailButton(const juce::String& id) const noexcept;
    /** The close button of the panel header; visible while a panel is open. */
    juce::Button& getCloseButton() noexcept;

    /** Opens the panel with this id (closing another one). */
    void openPanel(const juce::String& id);
    /** Closes the open panel, if any. */
    void closePanel();
    /** Id of the open panel; empty while closed. */
    juce::String getOpenPanelId() const;
    bool isPanelOpen() const noexcept;

    /** Whether the open panel lies over the viewport (stored only, see the file comment). */
    void setOverlayMode(bool overlays);
    bool isOverlayMode() const noexcept;

    /** Called on the message thread after the open panel changed. */
    std::function<void()> onOpenPanelChanged;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    struct Entry
    {
        juce::String id;
        juce::String title;
        juce::Path icon;
        std::unique_ptr<juce::Component> content;
        std::unique_ptr<IconButton> button;
    };

    void setOpenPanel(const juce::String& id, bool returnFocus);
    Entry* findEntry(const juce::String& id) noexcept;
    const Entry* findEntry(const juce::String& id) const noexcept;
    void updateChildren();

    std::vector<Entry> panels;
    juce::String openId;
    bool overlayMode = false;
    std::unique_ptr<TextLine> titleLine;
    std::unique_ptr<IconButton> closeButton;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SidePanelHost)
};
} // namespace nowave
