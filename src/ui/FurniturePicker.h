// Furniture picker (phase-5 plan 3.1; stub from P5-01, P5-11 implements): the 23 furniture types of
// the catalogue (furnitureItemKeys()) as buttons in groups (seating, tables and desks, storage,
// music and studio, other). A click reports the item's catalogue key once and closes the
// juce::CallOutBox the picker sits in; the viewport then places the piece (RoomEdit::Kind::Add,
// P5-04/P5-11). A catalogue key the group table does not know (a newer catalogue) is listed under
// "Other" with a name made from the key, so every item stays reachable.
//
// Look: No Cheats tokens. The picker brings its own NoCheatsLookAndFeel (a subclass that also draws
// the call-out frame: --panel-elevated, --border, radius 12), because it is shown in a CallOutBox
// on the desktop (launch()): a child of the editor would lie under the GL viewport (a native child
// window, P5-08a-2), and a desktop window does not inherit the editor's look and feel. The size
// follows the widest name at the button font, so no name is cut.
//
// Threads: message thread only. The callback runs on the message thread, at most once per picker.
// Errors: none; an empty catalogue gives a picker without buttons.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace nowave
{
class FurniturePicker : public juce::Component
{
public:
    /** One furniture type: catalogue key and English display name. */
    struct Entry
    {
        std::string item;
        juce::String name;
    };
    /** A group of the picker in display order. */
    struct Group
    {
        juce::String title;
        std::vector<Entry> entries;
    };
    /** The catalogue's items in their groups and display order: every key of furnitureItemKeys() exactly once. */
    static std::vector<Group> groups();

    /** `onPicked` gets the catalogue key of the chosen furniture type. */
    explicit FurniturePicker(std::function<void(const std::string& item)> onPicked);
    ~FurniturePicker() override;

    /** The button of `item`, nullptr if there is none (tests, accessibility). */
    juce::Button* getButton(std::string_view item) const noexcept;
    int getNumButtons() const noexcept { return static_cast<int>(buttons.size()); }

    /**
     * Shows `picker` in a juce::CallOutBox on the desktop that points at `screenArea` (the "Add..."
     * button in screen coordinates) and gives it the picker's look and feel. The box closes on a pick,
     * Esc or a click outside it and deletes itself and the picker. Returns the box (it may be gone by
     * the next message; keep a SafePointer).
     */
    static juce::CallOutBox& launch(std::unique_ptr<FurniturePicker> picker, juce::Rectangle<int> screenArea);

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    struct ItemButton;
    void pick(const std::string& item);

    std::unique_ptr<juce::LookAndFeel> lookAndFeel; // first: outlives the children
    std::function<void(const std::string& item)> pickedCallback;
    std::unique_ptr<juce::Label> title;
    std::vector<std::unique_ptr<juce::Label>> captions;
    std::vector<std::unique_ptr<ItemButton>> buttons;
    std::vector<int> groupOfButton;
    int columnWidth = 0;
    bool picked = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FurniturePicker)
};
} // namespace nowave
