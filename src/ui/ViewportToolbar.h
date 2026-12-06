#pragma once

#include "PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <string>

namespace nowave
{
class FurniturePicker;

/**
 * Tooltip of the toolbar's controls while the room's furniture cannot be changed (P5-11, P4-11-E1):
 * one English sentence per reason (no room, room file, mesh without a scene document); empty for
 * RoomEditBlock::none. Pure function.
 */
juce::String toolbarTooltip(RoomEditBlock block);

/**
 * Narrow toolbar of the 3D viewport (phase-4 plan 3.3, assumption 4; P4-07 implements, P4-09
 * styles, P5-11 adds "Add..."): the furnishing switch "Furniture" (not automatable, Q21), "Edit"
 * (edit mode), "Add..." (the furniture picker) and "Reset". It only reports the user's actions
 * through the callbacks; Viewport3DComponent turns them into RoomEdits (SetFurnishing, Add, Reset)
 * and its edit mode.
 *
 * Room state (setRoom, from RoomView::block): an editable room (RoomEditBlock::none: a preset or a
 * scene) enables the controls; otherwise all four are disabled and their tooltip is
 * toolbarTooltip(block). "Edit" and "Add..." also need the furniture switched on. A change of the
 * room state that ends edit mode reports onEditModeChanged(false); one that forbids adding closes an
 * open picker.
 *
 * "Add..." opens a FurniturePicker through presentPicker (by default FurniturePicker::launch: a
 * CallOutBox on the desktop pointing at the button, above the GL viewport); a pick reports
 * onAddFurniture(item) if adding is still allowed then. An open picker is closed when the toolbar
 * goes.
 *
 * Threads: message thread only.
 */
class ViewportToolbar final : public juce::Component
{
public:
    ViewportToolbar();
    ~ViewportToolbar() override;

    std::function<void(bool enabled)> onFurnishingChanged;     // the user flipped "Furniture"
    std::function<void(bool editing)> onEditModeChanged;       // edit mode on or off
    std::function<void()> onReset;                             // the user clicked "Reset"
    std::function<void(const std::string& item)> onAddFurniture; // the user picked a furniture type after "Add..."
    /**
     * Shows the picker of "Add..." for `screenArea` (the button in screen coordinates). Default:
     * FurniturePicker::launch. Tests replace it to get the picker without a desktop window.
     */
    std::function<void(std::unique_ptr<FurniturePicker> picker, juce::Rectangle<int> screenArea)> presentPicker;

    /** The room the controls act on (see the class comment). Does not report onFurnishingChanged. */
    void setRoom(RoomEditBlock block, bool furnishingEnabled);
    /** Turns edit mode on (if allowed by the room state) or off; reports onEditModeChanged on a change. */
    void setEditMode(bool editing);
    bool isEditMode() const noexcept { return editMode; }
    bool isRoomEditable() const noexcept { return block == RoomEditBlock::none; }
    RoomEditBlock getRoomBlock() const noexcept { return block; }
    /** True in an editable room with the furniture switched on: "Edit" and "Add..." work. */
    bool canChangeFurniture() const noexcept { return isRoomEditable() && furnishingOn; }
    /** What "Add..." does: a new picker through presentPicker (nothing if adding is not allowed). */
    void showFurniturePicker();

    /** Width the four controls need (labels at the look and feel's 24-px button font). */
    static constexpr int kPreferredWidth = 288;

    // The controls, for tests (click with setToggleState(..., juce::sendNotificationSync) or onClick).
    juce::ToggleButton& getFurnitureSwitch() noexcept { return furnitureSwitch; }
    juce::TextButton& getEditButton() noexcept { return editButton; }
    juce::TextButton& getAddButton() noexcept { return addButton; }
    juce::TextButton& getResetButton() noexcept { return resetButton; }

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void updateControls();
    void closePicker();

    juce::ToggleButton furnitureSwitch { "Furniture" };
    juce::TextButton editButton { "Edit" };
    juce::TextButton addButton { "Add..." };
    juce::TextButton resetButton { "Reset" };
    RoomEditBlock block = RoomEditBlock::noRoom;
    bool furnishingOn = false;
    bool editMode = false;
    juce::Component::SafePointer<juce::CallOutBox> openPicker; // the default presenter's box

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ViewportToolbar)
};
} // namespace nowave
