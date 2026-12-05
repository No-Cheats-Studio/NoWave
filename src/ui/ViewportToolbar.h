#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace nowave
{
/**
 * Narrow toolbar of the 3D viewport (phase-4 plan 3.3, assumption 4; P4-07 implements, P4-09
 * styles): the furnishing switch "Furniture" (not automatable, Q21), "Edit" (edit mode) and
 * "Reset". It only reports the user's actions through the callbacks; Viewport3DComponent turns
 * them into RoomEdits (SetFurnishing, Reset) and its edit mode.
 *
 * Room state (setRoom): an editable room (a preset or a scene) enables the controls; a room file
 * (OBJ/FBX) or no room disables all three and their tooltip says why. "Edit" also needs the
 * furniture switched on. A change of the room state that ends edit mode reports
 * onEditModeChanged(false).
 *
 * Threads: message thread only.
 */
class ViewportToolbar final : public juce::Component
{
public:
    ViewportToolbar();
    ~ViewportToolbar() override;

    std::function<void(bool enabled)> onFurnishingChanged; // the user flipped "Furniture"
    std::function<void(bool editing)> onEditModeChanged;   // edit mode on or off
    std::function<void()> onReset;                         // the user clicked "Reset"

    /** The room the controls act on (see the class comment). Does not report onFurnishingChanged. */
    void setRoom(bool editable, bool furnishingEnabled);
    /** Turns edit mode on (if allowed by the room state) or off; reports onEditModeChanged on a change. */
    void setEditMode(bool editing);
    bool isEditMode() const noexcept { return editMode; }
    bool isRoomEditable() const noexcept { return roomEditable; }

    /** Width the three controls need at their font size. */
    static constexpr int kPreferredWidth = 236;

    /** Tooltip of the controls in a room that cannot be edited. */
    static constexpr const char* kNotEditableTooltip =
        "Furniture can only be changed in a room preset or a scene, not in a room file (OBJ/FBX).";

    // The controls, for tests (click with setToggleState(..., juce::sendNotificationSync) or onClick).
    juce::ToggleButton& getFurnitureSwitch() noexcept { return furnitureSwitch; }
    juce::TextButton& getEditButton() noexcept { return editButton; }
    juce::TextButton& getResetButton() noexcept { return resetButton; }

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void updateControls();

    juce::ToggleButton furnitureSwitch { "Furniture" };
    juce::TextButton editButton { "Edit" };
    juce::TextButton resetButton { "Reset" };
    bool roomEditable = false;
    bool furnishingOn = false;
    bool editMode = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ViewportToolbar)
};
} // namespace nowave
