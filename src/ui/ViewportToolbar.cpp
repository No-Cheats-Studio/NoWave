#include "ui/ViewportToolbar.h"

#include "ui/FurniturePicker.h"
#include "ui/Palette.h"

#include <initializer_list>
#include <utility>

namespace nowave
{
namespace
{
namespace tk = token;

// Widths of the controls at the 24-px button font (labels measured in the viewport tests).
constexpr int kPadding = tk::space1;
constexpr int kGap = tk::space1;
constexpr int kSwitchWidth = 104; // switch box 4 + 28, gap 8, "Furniture" at 13 px
constexpr int kEditWidth = 48;
constexpr int kAddWidth = 60;
constexpr int kResetWidth = 56;
static_assert(2 * kPadding + kSwitchWidth + kEditWidth + kAddWidth + kResetWidth + 3 * kGap
                  <= ViewportToolbar::kPreferredWidth,
              "the four controls must fit into kPreferredWidth");

juce::Colour col(uint32_t argb) noexcept
{
    return juce::Colour(argb);
}
} // namespace

juce::String toolbarTooltip(RoomEditBlock block)
{
    switch (block)
    {
    case RoomEditBlock::none:
        return {};
    case RoomEditBlock::noRoom:
        return "No room to furnish: no room is loaded, or the room of the saved state could not be built. "
               "Open a room preset or a scene.";
    case RoomEditBlock::roomFile:
        return "Furniture can only be changed in a room preset or a scene, not in a room file (OBJ/FBX).";
    case RoomEditBlock::notEditableSource:
        return "This room is a mesh without a scene, so its furniture cannot be changed. "
               "Open a room preset or a scene.";
    }
    return "The furniture of this room cannot be changed."; // a reason added later
}

ViewportToolbar::ViewportToolbar()
{
    furnitureSwitch.setColour(juce::ToggleButton::textColourId, col(tk::textPrimary));
    furnitureSwitch.onClick = [this]
    {
        furnishingOn = furnitureSwitch.getToggleState();
        if (!furnishingOn)
            setEditMode(false); // nothing left to edit
        updateControls();
        if (onFurnishingChanged)
            onFurnishingChanged(furnishingOn);
    };
    addAndMakeVisible(furnitureSwitch);

    // "Edit" toggles: the look and feel rests it as a secondary button and fills it when on.
    editButton.setClickingTogglesState(true);
    editButton.onClick = [this] { setEditMode(editButton.getToggleState()); };
    addAndMakeVisible(editButton);

    for (juce::TextButton* button : { &addButton, &resetButton })
    {
        button->setColour(juce::TextButton::buttonColourId, col(tk::fill2)); // secondary buttons
        addAndMakeVisible(*button);
    }
    addButton.onClick = [this] { showFurniturePicker(); };
    resetButton.onClick = [this]
    {
        if (onReset)
            onReset();
    };

    presentPicker = [this](std::unique_ptr<FurniturePicker> picker, juce::Rectangle<int> screenArea)
    { openPicker = &FurniturePicker::launch(std::move(picker), screenArea); };
    updateControls();
}

ViewportToolbar::~ViewportToolbar()
{
    closePicker();
}

void ViewportToolbar::setRoom(RoomEditBlock newBlock, bool furnishingEnabled)
{
    block = newBlock;
    furnishingOn = isRoomEditable() && furnishingEnabled;
    if (!canChangeFurniture())
    {
        setEditMode(false);
        closePicker(); // a pick would come too late for this room
    }
    updateControls();
}

void ViewportToolbar::setEditMode(bool editing)
{
    const bool next = editing && canChangeFurniture();
    editButton.setToggleState(next, juce::dontSendNotification);
    if (next == editMode)
        return;
    editMode = next;
    if (onEditModeChanged)
        onEditModeChanged(editMode);
}

void ViewportToolbar::showFurniturePicker()
{
    if (!canChangeFurniture() || !presentPicker)
        return;
    closePicker();
    auto picker = std::make_unique<FurniturePicker>(
        [safe = juce::Component::SafePointer<ViewportToolbar>(this)](const std::string& item)
        {
            // The toolbar may be gone (editor closed) or the room changed while the picker was open.
            if (safe != nullptr && safe->canChangeFurniture() && safe->onAddFurniture)
                safe->onAddFurniture(item);
        });
    presentPicker(std::move(picker), addButton.getScreenBounds());
}

void ViewportToolbar::closePicker()
{
    if (auto* box = openPicker.getComponent())
        box->dismiss();
    openPicker = nullptr;
}

void ViewportToolbar::updateControls()
{
    furnitureSwitch.setToggleState(furnishingOn, juce::dontSendNotification);
    furnitureSwitch.setEnabled(isRoomEditable());
    editButton.setEnabled(canChangeFurniture());
    addButton.setEnabled(canChangeFurniture());
    resetButton.setEnabled(isRoomEditable());
    if (isRoomEditable())
    {
        furnitureSwitch.setTooltip("Show the furniture of the room or leave the room empty (also for the sound).");
        editButton.setTooltip(furnishingOn ? "Edit mode: click a piece of furniture, drag it to move it, R turns it by "
                                             "15 degrees, Del removes it."
                                           : "Switch the furniture on to edit it.");
        addButton.setTooltip(furnishingOn ? "Add a piece of furniture: pick a type, it stands where the middle of "
                                            "the view meets the floor."
                                          : "Switch the furniture on to add furniture.");
        resetButton.setTooltip("Put every moved or removed piece back where the room generator placed it and drop "
                               "the added pieces.");
    }
    else
    {
        const juce::String reason = toolbarTooltip(block);
        for (juce::Button* button :
             std::initializer_list<juce::Button*> { &furnitureSwitch, &editButton, &addButton, &resetButton })
            button->setTooltip(reason);
    }
}

void ViewportToolbar::paint(juce::Graphics& g)
{
    g.setColour(col(tk::scrim));
    g.fillRoundedRectangle(getLocalBounds().toFloat(), tk::radiusS);
}

void ViewportToolbar::resized()
{
    auto area = getLocalBounds().reduced(kPadding, 2);
    furnitureSwitch.setBounds(area.removeFromLeft(kSwitchWidth));
    area.removeFromLeft(kGap);
    editButton.setBounds(area.removeFromLeft(kEditWidth));
    area.removeFromLeft(kGap);
    addButton.setBounds(area.removeFromLeft(kAddWidth));
    area.removeFromLeft(kGap);
    resetButton.setBounds(area.removeFromLeft(kResetWidth));
}
} // namespace nowave
