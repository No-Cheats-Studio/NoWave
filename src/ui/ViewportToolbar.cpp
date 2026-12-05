#include "ui/ViewportToolbar.h"

#include "ui/Palette.h"

#include <initializer_list>

namespace nowave
{
ViewportToolbar::ViewportToolbar()
{
    furnitureSwitch.setColour(juce::ToggleButton::textColourId, palette::text);
    furnitureSwitch.setColour(juce::ToggleButton::tickColourId, palette::accentSky);
    furnitureSwitch.setColour(juce::ToggleButton::tickDisabledColourId, palette::textSubtle);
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

    for (juce::TextButton* button : { &editButton, &resetButton })
    {
        button->setColour(juce::TextButton::buttonColourId, palette::viewportButton);
        button->setColour(juce::TextButton::buttonOnColourId, palette::surfaceActive);
        button->setColour(juce::TextButton::textColourOffId, palette::text);
        button->setColour(juce::TextButton::textColourOnId, palette::textStrong);
        addAndMakeVisible(*button);
    }
    editButton.setClickingTogglesState(true);
    editButton.onClick = [this] { setEditMode(editButton.getToggleState()); };
    resetButton.onClick = [this]
    {
        if (onReset)
            onReset();
    };
    updateControls();
}

ViewportToolbar::~ViewportToolbar() = default;

void ViewportToolbar::setRoom(bool editable, bool furnishingEnabled)
{
    roomEditable = editable;
    furnishingOn = editable && furnishingEnabled;
    if (!roomEditable || !furnishingOn)
        setEditMode(false);
    updateControls();
}

void ViewportToolbar::setEditMode(bool editing)
{
    const bool next = editing && roomEditable && furnishingOn;
    editButton.setToggleState(next, juce::dontSendNotification);
    if (next == editMode)
        return;
    editMode = next;
    if (onEditModeChanged)
        onEditModeChanged(editMode);
}

void ViewportToolbar::updateControls()
{
    furnitureSwitch.setToggleState(furnishingOn, juce::dontSendNotification);
    furnitureSwitch.setEnabled(roomEditable);
    editButton.setEnabled(roomEditable && furnishingOn);
    resetButton.setEnabled(roomEditable);
    if (roomEditable)
    {
        furnitureSwitch.setTooltip("Show the furniture of the room or leave the room empty (also for the sound).");
        editButton.setTooltip(furnishingOn ? "Edit mode: click a piece of furniture, drag it to move it, R turns it by "
                                             "15 degrees, Del removes it."
                                           : "Switch the furniture on to edit it.");
        resetButton.setTooltip("Put every moved or removed piece back where the room generator placed it.");
    }
    else
    {
        for (juce::Button* button : std::initializer_list<juce::Button*> { &furnitureSwitch, &editButton, &resetButton })
            button->setTooltip(kNotEditableTooltip);
    }
}

void ViewportToolbar::paint(juce::Graphics& g)
{
    g.setColour(palette::overlay);
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 4.0f);
}

void ViewportToolbar::resized()
{
    auto area = getLocalBounds().reduced(4, 2);
    furnitureSwitch.setBounds(area.removeFromLeft(100));
    area.removeFromLeft(4);
    editButton.setBounds(area.removeFromLeft(60));
    area.removeFromLeft(4);
    resetButton.setBounds(area.removeFromLeft(60));
}
} // namespace nowave
