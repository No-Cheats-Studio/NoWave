// Stub of ui/FurniturePicker.h (P5-01); P5-11 implements the picker.

#include "ui/FurniturePicker.h"

#include <utility>

namespace nowave
{
FurniturePicker::FurniturePicker(std::function<void(const std::string& item)> onPicked)
    : pickedCallback(std::move(onPicked))
{
}

FurniturePicker::~FurniturePicker() = default;
} // namespace nowave
