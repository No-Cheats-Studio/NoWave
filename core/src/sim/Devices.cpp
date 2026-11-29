#include <nowave/sim/Devices.h>

#include "sim/VulkanContext.h"

#include <algorithm>
#include <cctype>

namespace nowave
{
std::optional<DeviceId> DeviceId::gpu(std::string_view uuidHex)
{
    if (uuidHex.size() != 32)
        return std::nullopt;
    std::string value = "gpu:";
    for (const char c : uuidHex)
    {
        if (!std::isxdigit(static_cast<unsigned char>(c)))
            return std::nullopt;
        value.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return DeviceId { std::move(value) };
}

std::optional<DeviceId> DeviceId::parse(std::string_view text)
{
    if (text == "auto")
        return automatic();
    if (text == "cpu")
        return cpu();
    if (text.rfind("gpu:", 0) == 0)
        return gpu(text.substr(4));
    return std::nullopt;
}

DeviceInfo cpuDeviceInfo()
{
    return { DeviceId::cpu(), std::string(kCpuDeviceName), DeviceKind::Cpu };
}

std::vector<DeviceInfo> listDevices()
{
    std::vector<DeviceInfo> devices = VulkanContext::listGpus();
    devices.push_back(cpuDeviceInfo());
    return devices;
}

std::optional<DeviceInfo> resolveDevice(const DeviceId& wanted, const std::vector<DeviceInfo>& devices)
{
    if (devices.empty())
        return std::nullopt;
    if (wanted.isAutomatic())
    {
        // A hardware GPU, otherwise NoWave's own CPU raytracer: a software Vulkan device
        // (lavapipe, SwiftShader) is slower than the CPU raytracer and only used when chosen.
        const auto gpu = std::find_if(devices.begin(), devices.end(), [](const DeviceInfo& device)
                                      { return device.kind == DeviceKind::DiscreteGpu
                                               || device.kind == DeviceKind::IntegratedGpu; });
        return gpu != devices.end() ? *gpu : cpuDeviceInfo();
    }
    const auto match = std::find_if(devices.begin(), devices.end(),
                                    [&](const DeviceInfo& device) { return device.id == wanted; });
    if (match != devices.end())
        return *match;
    if (wanted.isCpu())
        return cpuDeviceInfo();
    return std::nullopt;
}

DeviceId deviceIdFromSetting(std::string_view stored, const std::vector<DeviceInfo>& devices)
{
    if (stored.empty())
        return DeviceId::automatic();
    if (const auto parsed = DeviceId::parse(stored))
        return *parsed;
    const auto match = std::find_if(devices.begin(), devices.end(),
                                    [&](const DeviceInfo& device) { return device.name == stored; });
    return match != devices.end() ? match->id : DeviceId::automatic();
}
} // namespace nowave
