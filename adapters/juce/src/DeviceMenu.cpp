#include <nowave/juce/DeviceMenu.h>

namespace nowave::juce_adapter
{
std::vector<DeviceMenuEntry> makeDeviceMenu(const std::vector<DeviceInfo>& devices)
{
    std::vector<DeviceMenuEntry> menu;
    menu.push_back({ "Automatic", DeviceId::automatic() });
    juce::StringArray usedNames;
    for (const auto& device : devices)
    {
        const auto base = juce::String::fromUTF8(device.name.c_str());
        auto name = base;
        for (int copy = 2; usedNames.contains(name); ++copy)
            name = base + " (" + juce::String(copy) + ")";
        usedNames.add(name);
        menu.push_back({ name, device.id });
    }
    return menu;
}

int deviceMenuIndex(const std::vector<DeviceMenuEntry>& menu, const DeviceId& device) noexcept
{
    for (std::size_t i = 0; i < menu.size(); ++i)
        if (menu[i].id == device)
            return static_cast<int>(i);
    return 0;
}

void fillDeviceMenu(juce::ComboBox& box, const std::vector<DeviceMenuEntry>& menu, const DeviceId& selected)
{
    box.clear(juce::dontSendNotification);
    for (std::size_t i = 0; i < menu.size(); ++i)
        box.addItem(menu[i].name, static_cast<int>(i) + 1);
    box.setSelectedId(deviceMenuIndex(menu, selected) + 1, juce::dontSendNotification);
}

StatusText describeStatus(const EngineStatus& status)
{
    StatusText result;
    juce::StringArray tips;
    switch (status.status)
    {
        case SimulationStatus::Idle:
            result.text = "Idle";
            tips.add("The simulation starts when audio processing starts.");
            break;
        case SimulationStatus::NoRoom:
            result.text = "No room";
            result.tone = StatusTone::Warning;
            tips.add("No room is loaded: the reverb is silent, the dry signal passes.");
            break;
        case SimulationStatus::NoDevice:
            result.text = "No device";
            result.tone = StatusTone::Error;
            tips.add("No compute device is available: the reverb is silent.");
            break;
        case SimulationStatus::Computing:
            result.text = "Computing...";
            result.tone = StatusTone::Busy;
            tips.add("The room is being simulated; the previous reverb plays until the new one is ready.");
            break;
        case SimulationStatus::Ready:
            result.text = "Ready";
            result.tone = StatusTone::Good;
            tips.add("The reverb of the current room is playing.");
            break;
        case SimulationStatus::Failed:
            result.text = "Failed";
            result.tone = StatusTone::Error;
            tips.add("The last simulation failed (see the log): the reverb is silent.");
            break;
    }
    if (status.activeDevice.has_value())
    {
        const auto device = juce::String::fromUTF8(status.activeDevice->name.c_str());
        result.text << " | " << device;
        tips.add("Device: " + device);
    }
    if (status.fallbackActive)
    {
        result.text << " | CPU fallback";
        tips.add("The selected GPU is missing or failed; the CPU computes instead.");
        if (result.tone == StatusTone::Good)
            result.tone = StatusTone::Warning;
    }
    if (status.irTruncated && status.status == SimulationStatus::Ready)
    {
        result.text << " | IR shortened";
        tips.add("The impulse response was shortened (10 s limit or memory budget).");
        if (result.tone == StatusTone::Good)
            result.tone = StatusTone::Warning;
    }
    result.tooltip = tips.joinIntoString("\n");
    return result;
}
} // namespace nowave::juce_adapter
