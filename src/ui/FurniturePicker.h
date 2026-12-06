// Furniture picker (phase-5 plan 3.1; stub from P5-01, P5-11 implements): a popup with the 23
// furniture types of the catalogue (furnitureItemKeys()), grouped; picking one reports its
// catalogue key, the viewport then places the piece (RoomEdit::Kind::Add, P5-04/P5-11).
//
// Threads: message thread only. The callback runs on the message thread.
//
// Stub (P5-01): an empty component that draws nothing and never reports.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <string>

namespace nowave
{
class FurniturePicker : public juce::Component
{
public:
    /** `onPicked` gets the catalogue key of the chosen furniture type. */
    explicit FurniturePicker(std::function<void(const std::string& item)> onPicked);
    ~FurniturePicker() override;

private:
    std::function<void(const std::string& item)> pickedCallback;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FurniturePicker)
};
} // namespace nowave
