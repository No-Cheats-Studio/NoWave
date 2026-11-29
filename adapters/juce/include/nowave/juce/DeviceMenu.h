// JUCE adapter (NoWave::juce, phase-1 P11): the device dropdown and the status line of the
// plugin user interface.
#pragma once

#include <nowave/engine/EngineConfig.h>
#include <nowave/sim/Devices.h>

#include <juce_gui_basics/juce_gui_basics.h>

#include <vector>

namespace nowave::juce_adapter
{
struct DeviceMenuEntry
{
    juce::String name;
    DeviceId id;
};

/**
 * Entries of the device dropdown: "Automatic" first, then every device of `devices` (a list from
 * Engine::listDevices(): GPUs best first, the CPU last). Duplicate names get a number: "GPU (2)".
 */
std::vector<DeviceMenuEntry> makeDeviceMenu(const std::vector<DeviceInfo>& devices);

/** Index of `device` in `menu`; 0 ("Automatic") if it is not listed. */
int deviceMenuIndex(const std::vector<DeviceMenuEntry>& menu, const DeviceId& device) noexcept;

/** Fills `box` with `menu` (item id = index + 1) and selects `selected` without notification. */
void fillDeviceMenu(juce::ComboBox& box, const std::vector<DeviceMenuEntry>& menu, const DeviceId& selected);

enum class StatusTone
{
    Neutral, // idle
    Busy,    // computing
    Good,    // ready
    Warning, // ready with a fallback or a shortened IR, no room
    Error    // failed, no device
};

struct StatusText
{
    juce::String text;    // one line, e.g. "Ready | CPU | CPU fallback"
    juce::String tooltip; // explanation of every part
    StatusTone tone = StatusTone::Neutral;
};

/** Status line of the simulation: state, active device, CPU fallback and shortened IR. */
StatusText describeStatus(const EngineStatus& status);
} // namespace nowave::juce_adapter
